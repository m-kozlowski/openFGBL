#include "openfgbl/boot_contract.h"

OpenFgblBootDecision openfgbl_boot_decide(OpenFgblImageStatus image)
{
    OpenFgblBootDecision decision = {0};
    if (image.read_error_address) {
        decision.action = OPENFGBL_RECOVER_READ_ERROR;
    } else if (!openfgbl_image_valid(image)) {
        decision.action = OPENFGBL_RECOVER_INVALID_IMAGE;
        decision.write_bkp4 = true;
        decision.bkp4 = image.conf_crc_ok && image.appl_crc_ok ? OPENFGBL_BKP4_BAD_REGION_SIGNATURE : OPENFGBL_BKP4_BAD_IMAGE;
    } else {
        decision.action = OPENFGBL_BOOT_APPL;
    }
    return decision;
}
