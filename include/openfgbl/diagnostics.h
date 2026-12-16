#ifndef OPENFGBL_DIAGNOSTICS_H
#define OPENFGBL_DIAGNOSTICS_H

#include <fgbl/commands.h>
#include "openfgbl/boot_contract.h"

/* Stable wire values. Zero means that the field does not apply. */
enum {
    OPENFGBL_DIAG_CHECK = 1, OPENFGBL_DIAG_PREPARE, OPENFGBL_DIAG_ERASE,
    OPENFGBL_DIAG_PROGRAM, OPENFGBL_DIAG_VERIFY, OPENFGBL_DIAG_SUPPLY,
    OPENFGBL_DIAG_CLOCK_START, OPENFGBL_DIAG_HANDOFF, OPENFGBL_DIAG_WATCHDOG,
    OPENFGBL_DIAG_PROTECTION,
};

enum {
    OPENFGBL_DIAG_CRC = 1, OPENFGBL_DIAG_SIGNATURE, OPENFGBL_DIAG_READ,
    OPENFGBL_DIAG_NOT_WRITABLE, OPENFGBL_DIAG_ERASE_FAILED, OPENFGBL_DIAG_WRITE_FAILED,
    OPENFGBL_DIAG_MISMATCH, OPENFGBL_DIAG_TIMEOUT, OPENFGBL_DIAG_SETUP,
    OPENFGBL_DIAG_CHECKSUM,
};

void openfgbl_clock_diagnostics(FgblDiagnostics *report);
void openfgbl_supply_diagnostics(FgblDiagnostics *report);
void openfgbl_fdcan_diagnostics(FgblDiagnostics *report);
void openfgbl_image_failure(FgblDiagnosticEvent *event, OpenFgblImageStatus image);
/* Return the remaining work for this DIAGNOSTICS reply. */
uint8_t openfgbl_inspect(FgblDiagnostics *report, uint8_t *scratch, bool start);

#endif
