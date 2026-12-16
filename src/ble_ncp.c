#include "ble_ncp.h"
#include "ble_uart.h"
#include "bytes.h"
#include "openfgbl/platform_stm32h753.h"
#include "stm32h753xx.h"

#include <string.h>

/* BGAPI 2.x on the Air11 radio. Handles are local to the NCP database. */
enum {
    SYSTEM_BOOT = 0x0100,
    GAP_DATA = 0x030c, GAP_TIMING = 0x030e, GAP_START = 0x0314,
    CONNECTION_OPEN = 0x0800, CONNECTION_CLOSE = 0x0801, CONNECTION_PARAMETERS = 0x0805,
    MTU_EXCHANGED = 0x0900,
    ATTRIBUTE_VALUE = 0x0a00, CHARACTERISTIC_STATUS = 0x0a03, SEND_NOTIFICATION = 0x0a05,
    WRITE_HANDLE = 0x20, NOTIFY_HANDLE = 0x22, NO_LINK = 0xff, MAX_VALUE = 244,
    NO_MEMORY = 0x0182, INVALID_STATE = 0x0101,
};

static struct {
    uint8_t frame[260];
    unsigned used, length;
    uint32_t started;
    BleReceive receive;
    uint8_t link, limit;
    bool subscribed, booting, advertise, tune;
} radio;

bool ble_ncp_connected(void)
{
    return radio.link != NO_LINK;
}

bool ble_ncp_subscribed(void)
{
    return radio.subscribed;
}

bool ble_ncp_start(BleReceive receive)
{
    radio.link = NO_LINK;
    radio.used = 0;
    radio.subscribed = radio.advertise = radio.tune = false;
    radio.receive = receive;
    if (!ble_uart_start()) return false;
    radio.booting = true;
    radio.started = openfgbl_millis();
    return true;
}

void ble_ncp_stop(void)
{
    ble_uart_stop();
    radio.link = NO_LINK;
    radio.subscribed = false;
}

/* Return a complete frame length, zero while idle or -1 on loss of framing. */
static int read_frame(void)
{
    for (;;) {
        int b = ble_uart_read();
        if (b == -2) return -1;
        if (b < 0) {
            if (radio.used && openfgbl_millis() - radio.started >= 250u) return -1;
            return 0;
        }
        if (!radio.used) {
            if ((b & 0xf8) != 0x20 && (b & 0xf8) != 0xa0) return -1;
            radio.started = openfgbl_millis();
        }
        radio.frame[radio.used++] = (uint8_t)b;
        if (radio.used == 2) {
            radio.length = 4u + ((radio.frame[0] & 7u) << 8) + b;
            if (radio.length > sizeof radio.frame) return -1;
        }
        if (radio.used >= 4 && radio.used == radio.length) {
            radio.used = 0;
            return (int)radio.length;
        }
    }
}

static uint16_t frame_id(void)
{
    return ((uint16_t)radio.frame[2] << 8) | radio.frame[3];
}

static bool event(void)
{
    const uint8_t *p = radio.frame + 4;
    unsigned n = radio.length - 4;
    switch (frame_id()) {
    case SYSTEM_BOOT:
        return false;
    case CONNECTION_OPEN:
        if (n < 9 || p[7] || p[8] == NO_LINK || ble_ncp_connected()) return false;
        radio.link = p[8];
        radio.limit = 20;
        radio.tune = true;
        break;
    case CONNECTION_CLOSE:
        if (n < 3 || p[2] != radio.link) return false;
        radio.link = NO_LINK;
        radio.tune = radio.subscribed = false;
        radio.advertise = true;
        break;
    case MTU_EXCHANGED:
        if (n < 3 || p[0] != radio.link || get_u16(p + 1) < 23) return false;
        radio.limit = get_u16(p + 1) > MAX_VALUE + 3 ? MAX_VALUE : get_u16(p + 1) - 3;
        break;
    case CHARACTERISTIC_STATUS:
        if (n < 6 || p[0] != radio.link || !ble_ncp_connected()) return false;
        if (get_u16(p + 1) == NOTIFY_HANDLE && p[3] == 1)
            radio.subscribed = (get_u16(p + 4) & 1u) != 0;
        break;
    case ATTRIBUTE_VALUE:
        if (n < 7 || p[0] != radio.link || !radio.subscribed || get_u16(p + 1) != WRITE_HANDLE ||
            get_u16(p + 4) || !p[6] || p[6] > radio.limit || n != 7u + p[6]) return false;
        return radio.receive(p + 7, p[6]);
    }
    return true;
}

static int command(uint16_t id, const uint8_t *data, uint8_t size)
{
    uint8_t header[] = {0x20, size, id >> 8, (uint8_t)id};
    if (!ble_uart_write(header, sizeof header) || !ble_uart_write(data, size)) return -1;
    uint32_t start = openfgbl_millis();
    do {
        int n = read_frame();
        if (n < 0) return -1;
        if (!n) continue;
        if (radio.frame[0] & 0x80) {
            /* A new link can reuse the same handle. Stop as soon as the
             * original subscription ends, even before the command reply. */
            if (!event() || (id == SEND_NOTIFICATION && !radio.subscribed)) return -1;
        } else {
            if (n < 6 || frame_id() != id) return -1;
            return get_u16(radio.frame + 4);
        }
    } while (openfgbl_millis() - start < 1000u);
    return -1;
}

static bool configure(void)
{
    /* Minimum and maximum advertising intervals in 625 us units (20 ms). */
    static const uint8_t timing[12] = {[1] = 32, [5] = 32};
    static const uint8_t scan[] = {0, 1, 0};
    static const char hex[] = "0123456789ABCDEF";
    /* Flags and a complete local name. Fold the whole UID into the suffix. */
    uint8_t ad[25] = {0, 0, 22, 2, 1, 6, 18, 9};
    memcpy(ad + 8, "OpenFGBL-", 9);
    uint32_t hash = 2166136261u;
    for (unsigned i = 0; i < 12; i++)
        hash = (hash ^ ((volatile const uint8_t *)UID_BASE)[i]) * 16777619u;
    for (unsigned i = 0; i < 8; i++) ad[17+i] = hex[(hash >> (28-4*i)) & 15u];
    return command(GAP_TIMING, timing, sizeof timing) == 0 &&
           command(GAP_DATA, ad, sizeof ad) == 0 && command(GAP_DATA, scan, sizeof scan) == 0;
}

bool ble_ncp_poll(void)
{
    int n = read_frame();
    if (n < 0) return false;
    if (radio.booting) {
        if (!n) return openfgbl_millis() - radio.started < 1500u;
        if (n < 12 || radio.frame[0] != 0xa0 || frame_id() != SYSTEM_BOOT || !configure()) return false;
        radio.booting = false;
        radio.advertise = true;
    } else if (n) {
        if (!(radio.frame[0] & 0x80) || !event()) return false;
        /* Let the service revoke approval before accepting a new link. */
        if (radio.advertise) return true;
    }

    if (radio.advertise) {
        static const uint8_t start[] = {0, 4, 2};
        radio.advertise = false;
        return command(GAP_START, start, sizeof start) == 0;
    }
    if (radio.tune) {
        /* Request 7.5 ms. A host may keep its own interval. */
        const uint8_t params[] = {radio.link, 6, 0, 6, 0, 0, 0, 44, 1, 0, 0, 255, 255};
        radio.tune = false;
        return command(CONNECTION_PARAMETERS, params, sizeof params) >= 0;
    }
    return true;
}

bool ble_ncp_notify(const uint8_t *data, uint16_t length)
{
    uint8_t value[4 + MAX_VALUE] = {radio.link, NOTIFY_HANDLE, 0};
    uint32_t start = openfgbl_millis();
    while (length) {
        if (!radio.subscribed || openfgbl_millis() - start >= 5000u) return false;
        uint8_t n = length < radio.limit ? length : radio.limit;
        value[3] = n;
        memcpy(value + 4, data, n);
        int status = command(SEND_NOTIFICATION, value, 4 + n);
        if (!radio.subscribed) return false;
        if (status == NO_MEMORY || status == INVALID_STATE) {
            uint32_t now = openfgbl_millis();
            while (openfgbl_millis() - now < 2u) {}
            continue;
        }
        if (status || radio.length < 8 || get_u16(radio.frame + 6) != n) return false;
        data += n;
        length -= n;
    }
    return true;
}
