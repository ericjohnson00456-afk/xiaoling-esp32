#pragma once

#include <esp_io_expander_tca9554.h>
#include <esp_log.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

class Tca9554 {
public:
    Tca9554() = default;
    Tca9554(const Tca9554&) = delete;
    Tca9554& operator=(const Tca9554&) = delete;

    ~Tca9554() {
        if (handle_) {
            esp_io_expander_del(handle_);
        }
    }

    bool Initialize(i2c_master_bus_handle_t bus, uint8_t address) {
        if (i2c_master_probe(bus, address, 100) != ESP_OK) {
            ESP_LOGW("TCA9554", "No response at 0x%02x", address);
            return false;
        }
        return Check(esp_io_expander_new_i2c_tca9554(bus, address, &handle_), "create");
    }

    bool SetOutputs(uint32_t pins) {
        return handle_ && Check(esp_io_expander_set_dir(handle_, pins, IO_EXPANDER_OUTPUT), "set outputs");
    }

    bool SetInputs(uint32_t pins) {
        return handle_ && Check(esp_io_expander_set_dir(handle_, pins, IO_EXPANDER_INPUT), "set inputs");
    }

    bool SetLevel(uint32_t pins, bool high) {
        return handle_ && Check(esp_io_expander_set_level(handle_, pins, high), "set level");
    }

    bool ResetPins(uint32_t pins, unsigned high_ms, unsigned low_ms) {
        if (!SetLevel(pins, true)) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(high_ms));
        if (!SetLevel(pins, false)) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(low_ms));
        return SetLevel(pins, true);
    }

    esp_io_expander_handle_t handle() const { return handle_; }

private:
    static bool Check(esp_err_t err, const char* operation) {
        if (err != ESP_OK) {
            ESP_LOGE("TCA9554", "%s failed: %s", operation, esp_err_to_name(err));
            return false;
        }
        return true;
    }

    esp_io_expander_handle_t handle_ = nullptr;
};
