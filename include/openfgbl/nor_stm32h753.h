#ifndef OPENFGBL_NOR_STM32H753_H
#define OPENFGBL_NOR_STM32H753_H

#include <stdbool.h>
#include <stdint.h>

void openfgbl_nor_stop(void);
int openfgbl_nor_identify(uint8_t jedec[3]);
int openfgbl_nor_read(uint32_t offset, uint8_t *destination, uint16_t length, bool wait);
int openfgbl_nor_erase(uint32_t offset, uint32_t length);
int openfgbl_nor_write(uint32_t offset, const uint8_t *source, uint16_t length);

#endif
