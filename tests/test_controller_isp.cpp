#include "pd3050_isp_bridge.hpp"
#include <cassert>
#include <cstring>
#include <string>
#include <vector>

static bool installed = true, transmitting = false;
static unsigned baud = 115200;
static uart_parity_t parity = UART_PARITY_ODD;
static uart_stop_bits_t stop = UART_STOP_BITS_2;
static size_t txFree = 512;
static std::string input;
static std::vector<std::string> writes;

bool uart_is_driver_installed(uart_port_t) { return installed; }
int uart_wait_tx_done(uart_port_t, unsigned ticks) { assert(!ticks); return transmitting; }
int uart_flush_input(uart_port_t) { input.clear(); return ESP_OK; }
int uart_set_baudrate(uart_port_t, uint32_t rate) { baud = rate; return ESP_OK; }
int uart_set_parity(uart_port_t, uart_parity_t value) { parity = value; return ESP_OK; }
int uart_set_stop_bits(uart_port_t, uart_stop_bits_t value) { stop = value; return ESP_OK; }
int uart_get_tx_buffer_free_size(uart_port_t, size_t *count) { *count = txFree; return ESP_OK; }
int uart_write_bytes(uart_port_t, const void *bytes, size_t size) {
    writes.emplace_back(static_cast<const char *>(bytes), size);
    return int(size);
}
int uart_read_bytes(uart_port_t, void *bytes, size_t capacity, unsigned ticks) {
    assert(!ticks);
    const auto count = std::min(input.size(), capacity);
    std::memcpy(bytes, input.data(), count);
    input.erase(0, count);
    return int(count);
}
uint32_t esp_random() { return 0xa12b34cd; }

int main() {
    pd3050::IspBridge bridge;
    const auto open = [&](uint32_t now) {
        return bridge.open(UART_NUM_1, 115200, UART_PARITY_ODD, UART_STOP_BITS_2, now);
    };
    installed = false;
    assert(open(0).status == 409);
    installed = true;
    transmitting = true;
    assert(open(0).status == 409);
    transmitting = false;
    input = "old data";
    auto reply = open(0);
    assert(reply.status == 200 && std::string_view(reply.text) == "a12b34cd");
    assert(bridge.owns(UART_NUM_1) && !bridge.owns(UART_NUM_0));
    assert(input.empty());
    assert(open(1).status == 409);
    assert(bridge.request("baud deadbeef 2400", 2).status == 409);
    assert(bridge.request("io a12b34cd 7f", 3).status == 400);
    assert(bridge.request("baud a12b34cd 2400", 4).status == 200);
    assert(baud == 2400 && parity == UART_PARITY_EVEN && stop == UART_STOP_BITS_1);
    assert(bridge.request("io a12b34cd gg", 5).status == 400);
    input.assign("\x46\xb9", 2);
    reply = bridge.request("io a12b34cd 7f", 6);
    assert(reply.status == 200 && std::string_view(reply.text) == "46b9");
    assert(writes == std::vector<std::string>{"\x7f"});
    txFree = 5;
    assert(bridge.request("io a12b34cd fe", 7).status == 503);
    assert(writes.size() == 1);
    transmitting = true;
    assert(std::string_view(bridge.request("baud a12b34cd 19200", 8).text) == "wait");
    assert(baud == 2400);
    assert(bridge.request("io a12b34cd", 9).status == 200);
    transmitting = false;
    assert(bridge.request("baud a12b34cd 19200", 10).status == 200 && baud == 19200);
    assert(bridge.request("close a12b34cd", 11).status == 200 && !bridge.active());
    assert(baud == 115200 && parity == UART_PARITY_ODD && stop == UART_STOP_BITS_2);

    constexpr uint32_t started = UINT32_MAX - 100;
    assert(open(started).status == 200);
    assert(bridge.request("baud a12b34cd 2400", started).status == 200);
    bridge.service(started + 7999);
    assert(bridge.active());
    transmitting = true;
    bridge.service(started + 8000);
    assert(bridge.active());
    transmitting = false;
    bridge.service(started + 8001);
    assert(!bridge.active() && baud == 115200);
    assert(bridge.request("io a12b34cd", started + 8002).status == 409);
}
