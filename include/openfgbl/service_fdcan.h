#ifndef OPENFGBL_SERVICE_FDCAN_H
#define OPENFGBL_SERVICE_FDCAN_H

#include <stdbool.h>
#include <stdint.h>

#include <fgbl/service.h>

bool openfgbl_service_entry_requested(void);
int openfgbl_fdcan_init(FgblServiceIo *io);
void openfgbl_fdcan_stop(void);

#endif
