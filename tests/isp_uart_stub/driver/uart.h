#pragma once
#include <cstddef>
#include <cstdint>

enum uart_port_t { UART_NUM_0, UART_NUM_1 };
enum uart_parity_t { UART_PARITY_DISABLE, UART_PARITY_EVEN, UART_PARITY_ODD };
enum uart_stop_bits_t { UART_STOP_BITS_1, UART_STOP_BITS_2 };
constexpr int ESP_OK = 0;
bool uart_is_driver_installed(uart_port_t);
int uart_wait_tx_done(uart_port_t, unsigned);
int uart_flush_input(uart_port_t);
int uart_set_baudrate(uart_port_t, uint32_t);
int uart_set_parity(uart_port_t, uart_parity_t);
int uart_set_stop_bits(uart_port_t, uart_stop_bits_t);
int uart_get_tx_buffer_free_size(uart_port_t, size_t *);
int uart_write_bytes(uart_port_t, const void *, size_t);
int uart_read_bytes(uart_port_t, void *, size_t, unsigned);
