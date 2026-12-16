#ifndef OPENFGBL_SERVICE_BLE_H
#define OPENFGBL_SERVICE_BLE_H

#include <fgbl/service.h>

void openfgbl_ble_start(FgblService *service);
void openfgbl_ble_stop(void);
void openfgbl_ble_poll(void);
bool openfgbl_ble_active(void);

#endif
