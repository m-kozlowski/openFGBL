#include "openfgbl/ota.h"

#include "bytes.h"
#include "flash_sector.h"
#include "openfgbl/boot_contract.h"
#include "openfgbl/diagnostics.h"
#include "openfgbl/public_keys.h"
#include "region.h"
#include "signature.h"
#include "upgrade_file.h"

#include <bearssl_hash.h>
#include <string.h>

enum {
    PRIMARY = 0x58, TABLE_0005 = 0xa8, TABLE_0006 = 0x2a0,
    SIGNED_METADATA = PRIMARY + 512, ENTRY = 8, MAX_SEGMENTS = 255,
    SECTOR = FGBL_FLASH_SECTOR_SIZE, MAX_SECTORS = OPENFGBL_FGCB_SIZE / SECTOR,
};

typedef struct {
    uint32_t address;
    uint32_t length;
    uint32_t offset;
} Segment;

typedef struct {
    uint32_t base;
    uint32_t size;
    uint32_t count;
    uint32_t table_offset;
    uint32_t rest_crc; /* 0005 only */
    uint32_t until_check;
    bool started;
    OpenFgblOtaActivity activity;
    OpenFgblOtaCheckSupply check_supply;
    Segment segments[MAX_SEGMENTS];
    bool hash_sectors;
    bool bad_region_signature;
    uint32_t checkpoints[1 + MAX_SECTORS];
    uint8_t digests[MAX_SECTORS][32];
    uint8_t fgbl_digest[32];
} Update;

static Update update;

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint32_t size)
{
    /* Reflected IEEE CRC32, four bits per step. */
    static const uint32_t table[16] = {
        0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac,
        0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
        0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c,
        0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c,
    };
    for (uint32_t i = 0; i < size; i++) {
        crc ^= data[i];
        crc = (crc >> 4) ^ table[crc & 15];
        crc = (crc >> 4) ^ table[crc & 15];
    }
    return crc;
}

static uint8_t parse_header(UpgradeFile *file, uint8_t *header, uint8_t *target_id)
{
    update.table_offset = 0;
    static const char component[16] = "PacificFG";
    if (!upgrade_read(file, 0, header, PRIMARY) ||
        !bytes_equal(header + 0x48, component, sizeof(component))) return FGBL_DIAG_MALFORMED;

    const uint8_t *descriptor;
    if (bytes_equal(header, "OTA!0005", 8)) {
        update.table_offset = TABLE_0005;
        if (!upgrade_read(file, PRIMARY, header + PRIMARY, TABLE_0005 - PRIMARY)) return FGBL_DIAG_MALFORMED;
        if (get_u32(header + 0xa4) != ~crc32_update(UINT32_MAX, header, 0xa4)) return FGBL_DIAG_INVALID;
        descriptor = header + PRIMARY;
        update.rest_crc = get_u32(descriptor + 0x44);
        update.count = get_u32(descriptor + 0x48);
    } else if (bytes_equal(header, "OTA!0006", 8)) {
        update.table_offset = TABLE_0006;
        if (!upgrade_read(file, PRIMARY, header + PRIMARY, TABLE_0006 - PRIMARY)) return FGBL_DIAG_MALFORMED;
        descriptor = header + SIGNED_METADATA;
        update.count = get_u32(descriptor + 0x44);
    } else {
        return FGBL_DIAG_MALFORMED;
    }

    if (get_u32(descriptor) != 1) return FGBL_DIAG_MALFORMED;
    const uint8_t *target = descriptor + 4;
    if (bytes_equal(target, "FGBL", 4)) {
        update.base = OPENFGBL_FGBL_BASE;
        *target_id = FGBL_DIAG_FGBL;
        update.size = OPENFGBL_FGBL_SIZE;
    } else if (bytes_equal(target, "FGCB", 4)) {
        update.base = OPENFGBL_FGBL_BASE;
        *target_id = FGBL_DIAG_FGCB;
        update.size = OPENFGBL_FGCB_SIZE;
    } else if (bytes_equal(target, "CONF", 4)) {
        update.base = OPENFGBL_CONF_BASE;
        *target_id = FGBL_DIAG_CONF;
        update.size = OPENFGBL_CONF_SIZE;
    } else if (bytes_equal(target, "APPL", 4)) {
        update.base = OPENFGBL_APPL_BASE;
        *target_id = FGBL_DIAG_APPL;
        update.size = OPENFGBL_APPL_SIZE;
    } else if (bytes_equal(target, "APCX", 4)) {
        update.base = OPENFGBL_CONF_BASE;
        *target_id = FGBL_DIAG_APCX;
        update.size = OPENFGBL_APCX_SIZE;
    } else {
        return FGBL_DIAG_MALFORMED;
    }

    uint32_t rest = get_u32(descriptor + 0x40);
    if (!update.count || update.count > MAX_SEGMENTS || rest != file->size - update.table_offset ||
        rest <= ENTRY * update.count || rest > ENTRY * update.count + update.size) return FGBL_DIAG_MALFORMED;
    return FGBL_DIAG_OK;
}

static bool parse_table(const uint8_t *table, uint32_t size, bool *ordered)
{
    uint32_t offset = update.table_offset + ENTRY * update.count;
    uint32_t end = update.base + update.size;
    *ordered = true;
    for (unsigned i = 0; i < update.count; i++, table += ENTRY) {
        uint32_t length = get_u32(table), address = get_u32(table + 4);
        if (!length || length > size - offset || address < update.base ||
            address >= end || length > end - address) return false;
        /* Keep file order for the 0006 signature, even within a sector. */
        for (unsigned j = 0; j < i; j++) {
            const Segment *prev = &update.segments[j];
            if (address < prev->address + prev->length && prev->address < address + length) return false;
        }
        if (i && address < update.segments[i - 1].address) *ordered = false;
        update.segments[i] = (Segment){address, length, offset};
        offset += length;
    }
    return offset == size;
}

static bool read_table(UpgradeFile *file, uint8_t *table, bool *ordered)
{
    return upgrade_read(file, update.table_offset, table, ENTRY * update.count) &&
           parse_table(table, file->size, ordered);
}

/* Inspection borrows the service codec buffer. Preserve the signature
 * at the front while streaming the payload, without touching AXI SRAM. */
_Static_assert(TABLE_0006 + MAX_SEGMENTS * ENTRY <= FGBL_SERVICE_BLOCK_MAX, "OTA table exceeds scratch");
_Static_assert(SIGNED_METADATA + 2048 <= FGBL_SERVICE_BLOCK_MAX, "OTA read exceeds scratch");

bool openfgbl_ota_inspect(const FgblStorage *store, uint8_t *scratch, FgblDiagnostics *report, bool start)
{
    static UpgradeFile file;
    static uint32_t offset, crc;
    static br_sha256_context hash;
    if (start) {
        if (!upgrade_mount(&file, store, &report->scan_retries, &report->scan_recovered)) {
            report->volume = file.read_error ? FGBL_DIAG_READ_ERROR : FGBL_DIAG_MALFORMED;
            return true;
        }
        report->volume = FGBL_DIAG_OK;
        if (!upgrade_open(&file)) {
            report->file = file.read_error ? FGBL_DIAG_READ_ERROR :
                           file.missing ? FGBL_DIAG_INVALID : FGBL_DIAG_MALFORMED;
            return true;
        }
        report->file = FGBL_DIAG_OK;
        uint8_t status = parse_header(&file, scratch, &report->staged_target);
        if (update.table_offset) report->container = update.table_offset == TABLE_0005 ? 5 : 6;
        bool ordered;
        if (status != FGBL_DIAG_OK || !read_table(&file, scratch + update.table_offset, &ordered)) {
            if (status == FGBL_DIAG_OK) status = FGBL_DIAG_MALFORMED;
            report->integrity = file.read_error ? FGBL_DIAG_READ_ERROR : status;
            return true;
        }
        offset = update.table_offset + ENTRY * update.count;
        if (report->container == 5) {
            crc = crc32_update(UINT32_MAX, scratch + TABLE_0005, offset - TABLE_0005);
        } else if (openfgbl_public_keys.policy & OPENFGBL_REQUIRE_OTA0006_SIGNATURE) {
            br_sha256_init(&hash);
            br_sha256_update(&hash, scratch + SIGNED_METADATA, offset - SIGNED_METADATA);
        }
        return false;
    }

    bool authenticate = report->container == 6 && (openfgbl_public_keys.policy & OPENFGBL_REQUIRE_OTA0006_SIGNATURE);
    uint8_t *data = scratch + SIGNED_METADATA;
    uint32_t end = offset + SECTOR;
    if (end > file.size) end = file.size;
    while (offset < end) {
        uint32_t count = end - offset;
        if (count > 2048u) count = 2048u;
        if (!upgrade_read(&file, offset, data, count)) {
            report->integrity = FGBL_DIAG_READ_ERROR;
            return true;
        }
        if (report->container == 5) crc = crc32_update(crc, data, count);
        if (authenticate) br_sha256_update(&hash, data, count);
        offset += count;
    }
    if (offset < file.size) return false;
    if (report->container == 5) {
        report->integrity = ~crc == update.rest_crc ? FGBL_DIAG_OK : FGBL_DIAG_INVALID;
    } else if (authenticate) {
        uint8_t digest[32];
        br_sha256_out(&hash, digest);
        report->integrity = openfgbl_verify_signature(digest, scratch + PRIMARY) ? FGBL_DIAG_OK : FGBL_DIAG_INVALID;
    } else {
        report->integrity = FGBL_DIAG_NOT_REQUIRED;
    }
    return true;
}

/* Validation checks the supply every 2 KiB, including across segments.
 * Rereads during programming are guarded at flash operation boundaries. */
static bool read_payload(UpgradeFile *file, uint32_t offset, uint8_t *out, uint32_t length)
{
    if (!update.until_check) return upgrade_read(file, offset, out, length);
    while (length) {
        uint32_t n = length < update.until_check ? length : update.until_check;
        if (!upgrade_read(file, offset, out, n)) return false;
        length -= n;
        offset += n;
        out += n;
        update.until_check -= n;
        if (!update.until_check) {
            update.check_supply(false);
            if (!update.started) update.activity(true);
            update.started = true;
            update.until_check = 2048u;
        }
    }
    return true;
}

/* For an unordered table, check the file in its original order before
 * assembling the sectors. Bind each sector to its bytes from that pass. */
static bool check_unordered(UpgradeFile *file, uint8_t *scratch, br_sha256_context *body, uint32_t crc)
{
    br_sha256_context parts[MAX_SECTORS];
    for (unsigned i = 0; i < update.size / SECTOR; i++) br_sha256_init(&parts[i]);
    for (unsigned i = 0; i < update.count; i++) {
        const Segment *s = &update.segments[i];
        for (uint32_t pos = 0; pos < s->length;) {
            uint32_t offset = s->address - update.base + pos;
            uint32_t n = SECTOR - offset % SECTOR;
            if (n > s->length - pos) n = s->length - pos;
            if (!read_payload(file, s->offset + pos, scratch, n)) return false;
            if (body) br_sha256_update(body, scratch, n);
            else crc = crc32_update(crc, scratch, n);
            br_sha256_update(&parts[offset / SECTOR], scratch, n);
            pos += n;
        }
    }
    for (unsigned i = 0; i < update.size / SECTOR; i++) br_sha256_out(&parts[i], update.digests[i]);
    return body || ~crc == update.rest_crc;
}

/* Sparse containers omit erased spans. Their bytes contribute to CRC16
 * but are absent from both file formats' integrity checks. */
static bool load_sector(UpgradeFile *file, unsigned index, uint8_t *sector,
                        uint32_t *crc, br_sha256_context *body, bool capture)
{
    uint32_t address = update.base + index * SECTOR;
    uint32_t end = address + SECTOR;
    br_sha256_context part;
    if (update.hash_sectors) br_sha256_init(&part);
    memset(sector, 0xff, SECTOR);
    for (unsigned i = 0; i < update.count; i++) {
        const Segment *s = &update.segments[i];
        if (s->address >= end || s->address + s->length <= address) continue;
        uint32_t first = s->address > address ? s->address : address;
        uint32_t last = s->address + s->length;
        if (last > end) last = end;
        uint8_t *out = sector + (first - address);
        if (!read_payload(file, s->offset + (first - s->address), out, last - first)) return false;
        if (body) br_sha256_update(body, out, last - first);
        if (crc) *crc = crc32_update(*crc, out, last - first);
        if (update.hash_sectors) br_sha256_update(&part, out, last - first);
    }
    if (update.hash_sectors) {
        if (capture) {
            br_sha256_out(&part, update.digests[index]);
        } else {
            uint8_t digest[32];
            br_sha256_out(&part, digest);
            if (!bytes_equal(digest, update.digests[index], sizeof(digest))) return false;
        }
    }
    return true;
}

static void sector_digest(const uint8_t *sector, uint8_t digest[32])
{
    br_sha256_context hash;
    br_sha256_init(&hash);
    br_sha256_update(&hash, sector, SECTOR);
    br_sha256_out(&hash, digest);
}

static bool validate(UpgradeFile *file, uint8_t *sector, OpenFgblOtaVerify verify_0006, uint8_t *target)
{
    if (parse_header(file, sector, target) != FGBL_DIAG_OK) return false;
    bool has_rest_crc = update.table_offset == TABLE_0005;
    if (update.base == OPENFGBL_FGBL_BASE) {
        uint8_t deny = has_rest_crc ? OPENFGBL_DISALLOW_OTA0005_FGBL : OPENFGBL_DISALLOW_OTA0006_FGBL;
        if (openfgbl_public_keys.policy & deny) return false;
    }
    bool authenticate = !has_rest_crc && verify_0006 != NULL;
    uint32_t table_size = ENTRY * update.count;
    uint8_t *table = sector + update.table_offset;
    bool ordered;
    if (!read_table(file, table, &ordered)) return false;

    uint32_t payload = file->size - update.table_offset - table_size;
    update.until_check = payload < 2048u ? payload : 2048u;
    update.started = false;

    uint32_t crc = crc32_update(UINT32_MAX, table, table_size);
    update.checkpoints[0] = crc;
    br_sha256_context body;
    uint8_t signature[512];
    bool file_pass = !ordered && (authenticate || has_rest_crc);
    update.hash_sectors = authenticate || file_pass || (openfgbl_public_keys.policy & OPENFGBL_REQUIRE_APCX_SIGNATURES);
    if (authenticate) {
        memcpy(signature, sector + PRIMARY, sizeof(signature));
        br_sha256_init(&body);
        br_sha256_update(&body, sector + SIGNED_METADATA, TABLE_0006 - SIGNED_METADATA + table_size);
    }
    if (file_pass && !check_unordered(file, sector, authenticate ? &body : NULL, crc))
        return false;
    bool valid = true;
    bool bad_signature = false;
    OpenFgblRegionCheck region;
    for (uint32_t pos = 0; pos < update.size; pos += SECTOR) {
        uint32_t address = update.base + pos;
        update.check_supply(false);
        uint32_t *running_crc = !update.hash_sectors || (has_rest_crc && ordered) ? &crc : NULL;
        if (!load_sector(file, pos / SECTOR, sector, running_crc, authenticate && ordered ? &body : NULL, !file_pass))
            return false;
        update.checkpoints[1 + pos / SECTOR] = crc;
        /* FGBL 2.1 ends in its signature. Bind readback to all 128 KiB
         * without interpreting or changing the replacement's trailer. */
        if (address == OPENFGBL_FGBL_BASE) {
            sector_digest(sector, update.fgbl_digest);
            continue;
        }
        if (address == OPENFGBL_CONF_BASE || address == OPENFGBL_APPL_BASE)
            openfgbl_region_begin(&region, address);
        bool last = address + SECTOR == OPENFGBL_APPL_BASE || pos + SECTOR == update.size;
        openfgbl_region_update(&region, sector, SECTOR, last);
        if (last) {
            if (region.crc) valid = false;
            if (region.bad_signature) bad_signature = true;
        }
    }
    if (authenticate) {
        uint8_t digest[32];
        br_sha256_out(&body, digest);
        update.check_supply(false);
        if (!verify_0006(digest, signature)) return false;
    }
    if (!valid || (has_rest_crc && ordered && ~crc != update.rest_crc)) return false;
    update.bad_region_signature = bad_signature;
    return !bad_signature;
}

/* The address identifies the start of the operation that failed. */
static bool fail(FgblDiagnostics *report, uint8_t operation, uint8_t error, uint32_t address)
{
    report->failure = (FgblDiagnosticEvent){
        .operation = operation,
        .error = error,
        .region = address >= OPENFGBL_APPL_BASE ? FGBL_DIAG_APPL :
                  address >= OPENFGBL_CONF_BASE ? FGBL_DIAG_CONF :
                  address >= OPENFGBL_FGBL_BASE ? FGBL_DIAG_FGBL : 0,
        .address = address,
    };
    return false;
}

static bool prepare_sector(UpgradeFile *file, uint8_t *sector, unsigned index, FgblDiagnostics *report)
{
    uint32_t crc = update.checkpoints[index];
    if (load_sector(file, index, sector, update.hash_sectors ? NULL : &crc, NULL, false) &&
        (update.hash_sectors || crc == update.checkpoints[index + 1])) return true;
    return fail(report, OPENFGBL_DIAG_PREPARE, file->read_error ? OPENFGBL_DIAG_READ : OPENFGBL_DIAG_CHECKSUM,
                update.base + index * SECTOR);
}

static bool erase_sector(FgblStorage *store, uint32_t address, FgblDiagnostics *report)
{
    if (fgbl_erase(store, FGBL_TARGET_FGCB, address, SECTOR) == STORAGE_OK) return true;
    return fail(report, OPENFGBL_DIAG_ERASE, OPENFGBL_DIAG_ERASE_FAILED, address);
}

static bool program_sector(FgblStorage *store, uint32_t address, const uint8_t *sector, FgblDiagnostics *report)
{
    uint32_t failed;
    FgblStorageResult result = openfgbl_program_sector(store, address, sector, update.check_supply, &failed);
    if (result == STORAGE_OK) return true;
    uint8_t error = result == STORAGE_VERIFY_FAILURE ? OPENFGBL_DIAG_MISMATCH : OPENFGBL_DIAG_WRITE_FAILED;
    return fail(report, OPENFGBL_DIAG_PROGRAM, error, failed);
}

/* One extra erase for the entire update. A failed write must restart
 * from the beginning of the sector, including any earlier good chunks. */
static bool retry_sector(FgblStorage *store, uint32_t address, const uint8_t *sector, FgblDiagnostics *report)
{
    report->retry = report->failure;
    report->failure = (FgblDiagnosticEvent){0};
    report->retry_result = FGBL_DIAG_RETRY_INTERRUPTED;
    update.check_supply(true);
    bool ok;
    if (!store->can_erase_flash(store->context, address, SECTOR)) {
        ok = fail(report, OPENFGBL_DIAG_ERASE, OPENFGBL_DIAG_NOT_WRITABLE, address);
    } else {
        ok = erase_sector(store, address, report) && (!sector || program_sector(store, address, sector, report));
    }
    report->retry_result = ok ? FGBL_DIAG_RETRY_RECOVERED : FGBL_DIAG_RETRY_FAILED;
    return ok;
}

static bool program(UpgradeFile *file, uint8_t *sector, FgblStorage *store, FgblDiagnostics *report)
{
    /* Keep the first sector in RAM throughout the initial erase pass. */
    bool retried = false;
    update.until_check = 0;
    update.check_supply(false);
    if (!store->can_erase_flash || !store->can_erase_flash(store->context, update.base, update.size))
        return fail(report, OPENFGBL_DIAG_PREPARE, OPENFGBL_DIAG_NOT_WRITABLE, 0);
    if (!prepare_sector(file, sector, 0, report)) return false;
    for (uint32_t pos = 0; pos < update.size; pos += SECTOR) {
        uint32_t address = update.base + pos;
        update.check_supply(pos != 0);
        if (erase_sector(store, address, report)) continue;
        if (retried || !retry_sector(store, address, NULL, report)) return false;
        retried = true;
    }
    for (uint32_t pos = 0; pos < update.size; pos += SECTOR) {
        uint32_t address = update.base + pos;
        update.check_supply(true);
        if (pos && !prepare_sector(file, sector, pos / SECTOR, report)) return false;
        if (program_sector(store, address, sector, report)) continue;
        if (retried || !retry_sector(store, address, sector, report)) return false;
        retried = true;
    }
    return true;
}

OpenFgblOtaResult openfgbl_apply_update(FgblStorage *store, uint8_t sector[SECTOR],
                                        OpenFgblOtaActivity activity, OpenFgblOtaCheckSupply check_supply,
                                        OpenFgblOtaVerify verify_0006, FgblDiagnostics *report)
{
    UpgradeFile file;
    update.activity = activity;
    update.check_supply = check_supply;
    if (!upgrade_mount(&file, store, &report->nor_retries, &report->nor_recovered))
        return OPENFGBL_OTA_UNAVAILABLE;
    update.bad_region_signature = false;
    if (!upgrade_open(&file) || !validate(&file, sector, verify_0006, &report->target))
        return update.bad_region_signature ? OPENFGBL_OTA_BAD_REGION_SIGNATURE : OPENFGBL_OTA_REJECTED;
    if (!program(&file, sector, store, report)) return OPENFGBL_OTA_FAILED;

    check_supply(true);
    activity(false);
    if (update.base == OPENFGBL_FGBL_BASE) {
        for (uint32_t pos = 0; pos < SECTOR; pos += 4096) {
            if (fgbl_read(store, FGBL_TARGET_FGCB, update.base + pos, sector + pos, 4096) != STORAGE_OK) {
                fail(report, OPENFGBL_DIAG_VERIFY, OPENFGBL_DIAG_READ, update.base + pos);
                return OPENFGBL_OTA_VERIFY_FAILED;
            }
        }
        uint8_t digest[32];
        sector_digest(sector, digest);
        if (!bytes_equal(digest, update.fgbl_digest, sizeof(digest))) {
            fail(report, OPENFGBL_DIAG_VERIFY, OPENFGBL_DIAG_MISMATCH, update.base);
            return OPENFGBL_OTA_VERIFY_FAILED;
        }
    }
    OpenFgblImageStatus image = openfgbl_check_apcx(store);
    if (openfgbl_image_valid(image)) return OPENFGBL_OTA_APPLIED;
    openfgbl_image_failure(&report->failure, image);
    report->failure.operation = OPENFGBL_DIAG_VERIFY;
    return OPENFGBL_OTA_VERIFY_FAILED;
}
