#include "service_ble.h"
#include "ble_ncp.h"
#include "ble_noise.h"
#include "bytes.h"
#include "openfgbl/platform_stm32h753.h"
#include "openfgbl/service_commands.h"
#include "stm32h753xx.h"

#include <string.h>

enum { OFF, LISTENING, HELLO, PROOF, WAIT_RELEASE, WAIT_PRESS, WAIT_UP, APPROVED };
enum { PRESS = 0, READY = 1, ACK = 6, DEBOUNCE_MS = 40, APPROVAL_MS = 30000, FRAGMENT_MS = 2000 };

enum { PREFIX = 2, MAX_RECORD = PREFIX + FGBL_SERVICE_PACKET_MAX + BLE_TAG };

extern const uint8_t openfgbl_ble_trusted_keys[][32];
extern const size_t openfgbl_ble_trusted_count;

/* A radio restart preserves the last local approval. A system reset clears it. */
static uint8_t approved_key[32];
static bool has_approved_key;

static struct {
    FgblService *service;
    unsigned state;
    uint32_t started, changed, last_byte;
    uint16_t used, expected;
    uint8_t host[32];
    bool remember, awaiting;
    BleNoise noise;
    /* CAN owns the core buffers during the handshake. The radio can deliver
     * an incoming fragment while acknowledging the final notification. */
    uint8_t rx[MAX_RECORD], tx[MAX_RECORD];
} link;

bool openfgbl_ble_active(void)
{
    return link.state == APPROVED;
}

static void reset_scan(void)
{
    OpenFgblCommands *commands = link.service->handler_context;
    commands->scan.remaining = FGBL_DIAG_COMPLETE;
}

static void release(void)
{
    if (openfgbl_ble_active()) reset_scan();
    ble_noise_clear(&link.noise);
    link.state = LISTENING;
    link.used = link.expected = 0;
    link.awaiting = link.remember = false;
}

void openfgbl_ble_stop(void)
{
    release();
    link.state = OFF;
    ble_ncp_stop();
}

static bool complete(void)
{
    return link.expected && link.used == link.expected;
}

/* The prefix counts the transmitted body, including any Noise tag. */
static bool receive(const uint8_t *data, uint8_t size)
{
    if (complete() || link.used + size > sizeof link.rx) return false;
    memcpy(link.rx + link.used, data, size);
    link.used += size;
    link.last_byte = openfgbl_millis();
    if (link.used < PREFIX) return true;
    unsigned length = get_u16(link.rx);
    switch (link.state) {
    case LISTENING: /* The NCP can deliver a write during connection setup. */
    case HELLO:
        if (length != BLE_HELLO) return false;
        break;
    case PROOF:
        if (length != BLE_PROOF) return false;
        break;
    case APPROVED:
        if (link.awaiting) {
            if (length != 4 + BLE_TAG) return false;
        } else if (length < 10 + BLE_TAG || length > FGBL_SERVICE_PACKET_MAX + BLE_TAG) return false;
        break;
    default:
        return false;
    }
    link.expected = PREFIX + length;
    return link.used <= link.expected;
}

void openfgbl_ble_start(FgblService *service)
{
    link.service = service;
    /* Recovery can start before the manual entry check configured PF13. */
    RCC->AHB4ENR |= RCC_AHB4ENR_GPIOFEN;
    (void)RCC->AHB4ENR;
    GPIOF->MODER &= ~GPIO_MODER_MODE13;
    GPIOF->PUPDR &= ~GPIO_PUPDR_PUPD13;
    link.state = ble_ncp_start(receive) ? LISTENING : OFF;
}

static bool notify(uint16_t length)
{
    link.tx[0] = (uint8_t)length;
    link.tx[1] = (uint8_t)(length >> 8);
    return ble_ncp_notify(link.tx, PREFIX + length);
}

static bool send_record(const uint8_t *data, uint16_t length)
{
    memcpy(link.tx + PREFIX, data, length);
    return ble_noise_send(&link.noise, link.tx + PREFIX, length) && notify(length + BLE_TAG);
}

static int transmit(void *context, const uint8_t *packet, uint16_t length)
{
    (void)context;
    /* The radio acknowledges queueing. Require an authenticated host
     * receipt before a deferred action can run. */
    link.awaiting = packet[3] == FGBL_SERVICE_OK &&
        (packet[2] == FGBL_SERVICE_RESET || packet[2] == OPENFGBL_SERVICE_ENABLE_SECURITY);
    if (!send_record(packet, length)) return -1;
    if (!link.awaiting) return 0;
    uint32_t start = openfgbl_millis();
    while (!complete()) {
        if (openfgbl_millis() - start >= FRAGMENT_MS || !ble_ncp_poll() || !ble_ncp_subscribed()) return -1;
    }
    uint8_t receipt[] = {ACK, packet[2], packet[4], packet[5]};
    link.used = link.expected = 0;
    link.awaiting = false;
    return ble_noise_receive(&link.noise, link.rx + PREFIX, sizeof receipt) &&
           bytes_equal(link.rx + PREFIX, receipt, sizeof receipt) ? 0 : -1;
}

static bool trusted(void)
{
    for (size_t i = 0; i < openfgbl_ble_trusted_count; i++)
        if (bytes_equal(link.host, openfgbl_ble_trusted_keys[i], 32)) return true;
    return link.remember && has_approved_key && bytes_equal(link.host, approved_key, sizeof approved_key);
}

static bool ready(void)
{
    reset_scan();
    link.state = APPROVED;
    const uint8_t status = READY;
    return send_record(&status, 1);
}

static bool handshake(void)
{
    if (!complete()) return true;
    link.used = link.expected = 0;
    if (link.state == HELLO) {
        if (!ble_noise_respond(&link.noise, link.rx + PREFIX, link.tx + PREFIX)) return false;
        link.state = PROOF;
        return notify(BLE_CHALLENGE);
    }
    if (!ble_noise_finish(&link.noise, link.rx + PREFIX, link.host, &link.remember)) return false;
    if (trusted()) return ready();

    link.state = WAIT_RELEASE;
    link.changed = link.started = openfgbl_millis();
    const uint8_t status = PRESS;
    return send_record(&status, 1);
}

static bool approve(uint32_t now)
{
    bool pressed = (GPIOF->IDR & GPIO_IDR_ID13) == 0;
    if (pressed != (link.state == WAIT_PRESS)) {
        link.changed = now;
        return true;
    }
    if (now - link.changed < DEBOUNCE_MS) return true;
    link.changed = now;
    if (link.state == WAIT_RELEASE) link.state = WAIT_PRESS;
    else if (link.state == WAIT_PRESS) link.state = WAIT_UP;
    else {
        /* Finish the click before RESET can sample PF13 for manual entry. */
        if (link.remember) {
            memcpy(approved_key, link.host, sizeof approved_key);
            has_approved_key = true;
        }
        return ready();
    }
    return true;
}

static bool poll_link(void)
{
    if (!ble_ncp_poll()) return false;
    if (!ble_ncp_connected()) {
        if (link.state != LISTENING) release();
        return true;
    }
    uint32_t now = openfgbl_millis();
    if (link.state == LISTENING) {
        link.state = HELLO;
        link.started = now;
    }
    if (!openfgbl_ble_active()) {
        if (now - link.started >= APPROVAL_MS) return false;
        if (!ble_ncp_subscribed()) return link.state == HELLO && !link.used;
        if (link.state == HELLO || link.state == PROOF) return handshake();
        return approve(now);
    }
    if (!ble_ncp_subscribed()) return false;
    if (!complete()) return true;

    uint16_t size = link.used - PREFIX - BLE_TAG;
    link.used = link.expected = 0;
    uint8_t *request = link.rx + PREFIX;
    if (!ble_noise_receive(&link.noise, request, size) || request[0] != 0xa5) return false;
    return fgbl_service_packet(link.service, request, size, transmit, NULL) == 0;
}

void openfgbl_ble_poll(void)
{
    if (link.state == OFF) return;
    bool expired = link.used && openfgbl_millis() - link.last_byte >= FRAGMENT_MS;
    if (!expired && poll_link()) return;
    bool restart = link.state != LISTENING;
    openfgbl_ble_stop();
    if (restart) openfgbl_ble_start(link.service);
}
