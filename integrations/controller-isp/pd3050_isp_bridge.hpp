// Shared ESP UART transport for the PD-3050 browser ISP installer.
#pragma once
#include <cstdint>
#include <cstdio>
#include <string_view>
#include "driver/uart.h"
#include "esp_random.h"

namespace pd3050 {
struct Reply {
    int status = 200;
    char text[257]{};
    size_t size = 0;
};

inline Reply error(int status, const char *text) {
    Reply reply;
    reply.status = status;
    reply.size = std::snprintf(reply.text, sizeof reply.text, "%s", text);
    return reply;
}

// Call only on the UART's owner thread or under that owner's lock.
class IspBridge {
public:
    bool owns(uart_port_t port) const { return token_ && port_ == port; }
    bool active() const { return token_ != 0; }

    void service(uint32_t now) {
        if (active() && uint32_t(now - touched_) >= 8000) (void)restore();
    }

    Reply open(uart_port_t port, uint32_t baud, uart_parity_t parity, uart_stop_bits_t stop, uint32_t now) {
        service(now);
        if (active()) return error(409, "UART уже занят установщиком.");
        if (!uart_is_driver_installed(port)) return error(409, "UART не запущен.");
        if (uart_wait_tx_done(port, 0) != ESP_OK) return error(409, "UART передаёт данные. Повторите попытку.");
        if (uart_flush_input(port) != ESP_OK) return error(503, "Не удалось очистить вход UART.");
        port_ = port;
        normalBaud_ = baud;
        normalParity_ = parity;
        normalStop_ = stop;
        touched_ = now;
        token_ = esp_random();
        if (!token_) token_ = 1;
        Reply reply;
        reply.size = std::snprintf(reply.text, sizeof reply.text, "%08lx", static_cast<unsigned long>(token_));
        return reply;
    }

    Reply request(std::string_view command, uint32_t now) {
        service(now);
        const auto first = command.find(' ');
        if (first == command.npos) return error(400, "Неверная команда UART.");
        const auto operation = command.substr(0, first);
        command.remove_prefix(first + 1);
        const auto next = command.find(' ');
        const auto token = command.substr(0, next);
        const auto payload = next == command.npos ? std::string_view{} : command.substr(next + 1);
        char expected[9];
        std::snprintf(expected, sizeof expected, "%08lx", static_cast<unsigned long>(token_));
        if (!active() || token != expected) return error(409, "Сеанс UART завершён или занят другим окном.");
        if (operation == "close" && next == command.npos) {
            return restore() ? Reply{} : error(409, "UART завершает передачу и освободится автоматически.");
        }
        if (operation == "baud" && (payload == "2400" || payload == "19200")) {
            if (uart_wait_tx_done(port_, 0) != ESP_OK) return error(200, "wait");
            if (uart_set_baudrate(port_, payload == "2400" ? 2400 : 19200) != ESP_OK ||
                uart_set_parity(port_, UART_PARITY_EVEN) != ESP_OK ||
                uart_set_stop_bits(port_, UART_STOP_BITS_1) != ESP_OK || uart_flush_input(port_) != ESP_OK)
                return error(503, "Ошибка настройки UART для ISP.");
            configured_ = true;
            touched_ = now;
            return {};
        }
        if (operation != "io" || !configured_ || (payload.size() & 1) || payload.size() > 192)
            return error(400, "Неверный пакет UART.");
        uint8_t packet[128];
        const size_t count = payload.size() / 2;
        for (size_t i = 0; i < count; ++i) {
            const int high = nibble(payload[2*i]), low = nibble(payload[2*i+1]);
            if (high < 0 || low < 0) return error(400, "Неверные данные UART.");
            packet[i] = uint8_t(high * 16 + low);
        }
        if (count) {
            size_t available = 0;
            if (uart_get_tx_buffer_free_size(port_, &available) != ESP_OK || available < count + 32 ||
                uart_write_bytes(port_, packet, count) != int(count))
                return error(503, "Не удалось отправить пакет в UART.");
        }
        const int received = uart_read_bytes(port_, packet, sizeof packet, 0);
        if (received < 0) return error(503, "Ошибка чтения UART.");
        touched_ = now;
        Reply reply;
        constexpr char digits[] = "0123456789abcdef";
        for (int i = 0; i < received; ++i) {
            reply.text[2*i] = digits[packet[i] >> 4];
            reply.text[2*i+1] = digits[packet[i] & 15];
        }
        reply.size = 2 * received;
        return reply;
    }

private:
    static int nibble(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        return -1;
    }
    bool restore() {
        if (uart_wait_tx_done(port_, 0) != ESP_OK) return false;
        if (uart_set_baudrate(port_, normalBaud_) != ESP_OK ||
            uart_set_parity(port_, normalParity_) != ESP_OK ||
            uart_set_stop_bits(port_, normalStop_) != ESP_OK || uart_flush_input(port_) != ESP_OK) return false;
        token_ = 0;
        configured_ = false;
        return true;
    }

    bool configured_ = false;
    uint32_t token_ = 0, touched_ = 0, normalBaud_ = 0;
    uart_port_t port_ = UART_NUM_0;
    uart_parity_t normalParity_ = UART_PARITY_DISABLE;
    uart_stop_bits_t normalStop_ = UART_STOP_BITS_1;
};
} // namespace pd3050
