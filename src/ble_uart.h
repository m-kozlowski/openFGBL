#ifndef OPENFGBL_BLE_UART_H
#define OPENFGBL_BLE_UART_H

#include <stdbool.h>
#include <stdint.h>

/* Prepare the USART2 kernel clock. Return its frequency in Hz or zero. */
uint32_t ble_uart_clock_start(void);
void ble_uart_clock_release(void);

bool ble_uart_start(void);
void ble_uart_stop(void);

/* A read returns one byte, -1 for an empty ring or -2 for a lost stream.
 * Restart the link after a lost stream or a failed write. */
int ble_uart_read(void);
bool ble_uart_write(const uint8_t *data, uint16_t size);

#endif
