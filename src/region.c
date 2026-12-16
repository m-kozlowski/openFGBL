#include <fgbl/crc.h>
#include "region.h"
#include "openfgbl/diagnostics.h"
#include "openfgbl/public_keys.h"
#include "bytes.h"
#include "signature.h"

void openfgbl_region_begin(OpenFgblRegionCheck *region, uint32_t base)
{
    region->crc = UINT16_MAX;
    region->bad_signature = false;
    region->require_signature = base != OPENFGBL_FGBL_BASE &&
                                (openfgbl_public_keys.policy & OPENFGBL_REQUIRE_APCX_SIGNATURES);
    if (region->require_signature) br_sha256_init(&region->hash);
}

void openfgbl_region_update(OpenFgblRegionCheck *region, const uint8_t *data, uint32_t size, bool last)
{
    /* Including the big-endian CRC16 gives a zero remainder for a valid region. */
    region->crc = fgbl_crc16_update(region->crc, data, size);
    if (!region->require_signature) return;
    if (!last) {
        br_sha256_update(&region->hash, data, size);
        return;
    }
    if (region->crc) return;
    if (size < 522 || get_u32(data + size - 522) != 1) {
        region->bad_signature = true;
        return;
    }
    /* The eight-byte trailer header is part of the signed span. */
    uint8_t digest[32];
    br_sha256_update(&region->hash, data, size - 514);
    br_sha256_out(&region->hash, digest);
    region->bad_signature = !openfgbl_verify_signature(digest, data + size - 514);
}

static FgblStorageResult check_region(const FgblStorage *store, uint32_t base, uint32_t size,
                                      OpenFgblImageStatus *image)
{
    _Alignas(4) uint8_t block[1024];
    OpenFgblRegionCheck region;
    openfgbl_region_begin(&region, base);
    for (uint32_t pos = 0; pos < size; pos += sizeof(block)) {
        if (fgbl_read(store, FGBL_TARGET_FGCB, base + pos, block, sizeof(block)) != STORAGE_OK) {
            if (image && !image->read_error_address) image->read_error_address = base + pos;
            return STORAGE_READ_FAILURE;
        }
        if (base == OPENFGBL_APPL_BASE && pos == 0) {
            image->msp = get_u32(block);
            image->reset = get_u32(block + 4);
        }
        openfgbl_region_update(&region, block, sizeof(block), pos + sizeof(block) == size);
    }
    if (image && region.bad_signature && !image->bad_signature_region)
        image->bad_signature_region = base == OPENFGBL_CONF_BASE ? FGBL_DIAG_CONF : FGBL_DIAG_APPL;
    return region.crc ? STORAGE_VERIFY_FAILURE : STORAGE_OK;
}

FgblStorageResult openfgbl_check_fgbl(const FgblStorage *store)
{
    return check_region(store, OPENFGBL_FGBL_BASE, OPENFGBL_FGBL_SIZE, NULL);
}

OpenFgblImageStatus openfgbl_check_apcx(const FgblStorage *store)
{
    OpenFgblImageStatus image = {0};
    FgblStorageResult conf = check_region(store, OPENFGBL_CONF_BASE, OPENFGBL_CONF_SIZE, &image);
    FgblStorageResult appl = check_region(store, OPENFGBL_APPL_BASE, OPENFGBL_APPL_SIZE, &image);
    image.conf_crc_ok = conf == STORAGE_OK;
    image.appl_crc_ok = appl == STORAGE_OK;
    return image;
}

/* Preserve the same precedence as boot selection, including a failed
 * read of APPL following a CRC failure in CONF. */
void openfgbl_image_failure(FgblDiagnosticEvent *event, OpenFgblImageStatus image)
{
    *event = (FgblDiagnosticEvent){.operation = OPENFGBL_DIAG_CHECK};
    if (image.read_error_address) {
        event->error = OPENFGBL_DIAG_READ;
        event->address = image.read_error_address;
        event->region = event->address < OPENFGBL_APPL_BASE ? FGBL_DIAG_CONF : FGBL_DIAG_APPL;
    } else if (!image.conf_crc_ok || !image.appl_crc_ok) {
        event->error = OPENFGBL_DIAG_CRC;
        event->region = !image.conf_crc_ok ? FGBL_DIAG_CONF : FGBL_DIAG_APPL;
    } else {
        event->error = OPENFGBL_DIAG_SIGNATURE;
        event->region = image.bad_signature_region;
    }
}
