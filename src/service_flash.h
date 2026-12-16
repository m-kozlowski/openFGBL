#ifndef OPENFGBL_SERVICE_FLASH_H
#define OPENFGBL_SERVICE_FLASH_H

#include <fgbl/service.h>

FgblServiceReply openfgbl_service_request(void *context, uint8_t command, const uint8_t *request,
                                         uint16_t length, uint8_t *response);

#endif
