#include "wifi_board.h"
#include "adc_pdm_audio_codec.h"
#include "application.h"
#include "button.h"
#include "config.h"
#include "mcp_server.h"
#include "settings.h"
#include "system_info.h"
#include <esp_log.h>
#include <driver/i2c_master.h>
#include <driver/spi_common.h>
#include <esp_wifi.h>
#include <esp_event.h>
#include <vector>

#include "display/lcd_display.h"
#include <esp_lcd_panel_vendor.h>
#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include "esp_lcd_ili9341.h"

#include "assets/lang_config.h"
#include "anim_player.h"
#include "emoji_display.h"
#include "clock_face.h"
#include "problem_log.h"
#include "rome_time.h"
#include "scanner_led.h"
#include "servo_dog_ctrl.h"
#include "led_strip.h"
#include "driver/rmt_tx.h"
#include "device_state.h"
#include <ssid_manager.h>

#include "sdkconfig.h"

#ifdef CONFIG_ESP_HI_WEB_CONTROL_ENABLED
#include "esp_hi_web_control.h"
#include <esp_http_server.h>
#include <esp_app_desc.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <wifi_manager.h>
#include <cJSON.h>
#include <nvs.h>
#include <cctype>
#include <algorithm>
#include <atomic>
#include <functional>
#include <mutex>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#endif //CONFIG_ESP_HI_WEB_CONTROL_ENABLED

#define TAG "ESP_HI"

// Named static payloads: C++ compound-literal pointers must outlive panel init.
static const uint8_t st7735_cmd_b1[] = {0x05, 0x3A, 0x3A};
static const uint8_t st7735_cmd_b2[] = {0x05, 0x3A, 0x3A};
static const uint8_t st7735_cmd_b3[] = {0x05, 0x3A, 0x3A, 0x05, 0x3A, 0x3A};
static const uint8_t st7735_cmd_b4[] = {0x03};
static const uint8_t st7735_cmd_c0[] = {0x44, 0x04, 0x04};
static const uint8_t st7735_cmd_c1[] = {0xC0};
static const uint8_t st7735_cmd_c2[] = {0x0D, 0x00};
static const uint8_t st7735_cmd_c3[] = {0x8D, 0x6A};
static const uint8_t st7735_cmd_c4[] = {0x8D, 0xEE};
static const uint8_t st7735_cmd_c5[] = {0x08};
static const uint8_t st7735_cmd_e0[] = {0x0F, 0x10, 0x03, 0x03, 0x07, 0x02, 0x00, 0x02,
                                        0x07, 0x0C, 0x13, 0x38, 0x0A, 0x0E, 0x03, 0x10};
static const uint8_t st7735_cmd_e1[] = {0x10, 0x0B, 0x04, 0x04, 0x10, 0x03, 0x00, 0x03,
                                        0x03, 0x09, 0x17, 0x33, 0x0B, 0x0C, 0x06, 0x10};
static const uint8_t st7735_cmd_35[] = {0x00};
static const uint8_t st7735_cmd_3a[] = {0x05};
static const uint8_t st7735_cmd_36[] = {0xC8};

static const ili9341_lcd_init_cmd_t vendor_specific_init[] = {
    {0x11, NULL, 0, 120},  // Sleep out, Delay 120ms
    {0xB1, st7735_cmd_b1, sizeof(st7735_cmd_b1), 0},
    {0xB2, st7735_cmd_b2, sizeof(st7735_cmd_b2), 0},
    {0xB3, st7735_cmd_b3, sizeof(st7735_cmd_b3), 0},
    {0xB4, st7735_cmd_b4, sizeof(st7735_cmd_b4), 0},  // Dot inversion
    {0xC0, st7735_cmd_c0, sizeof(st7735_cmd_c0), 0},
    {0xC1, st7735_cmd_c1, sizeof(st7735_cmd_c1), 0},
    {0xC2, st7735_cmd_c2, sizeof(st7735_cmd_c2), 0},
    {0xC3, st7735_cmd_c3, sizeof(st7735_cmd_c3), 0},
    {0xC4, st7735_cmd_c4, sizeof(st7735_cmd_c4), 0},
    {0xC5, st7735_cmd_c5, sizeof(st7735_cmd_c5), 0},
    {0xE0, st7735_cmd_e0, sizeof(st7735_cmd_e0), 0},
    {0xE1, st7735_cmd_e1, sizeof(st7735_cmd_e1), 0},
    {0x35, st7735_cmd_35, sizeof(st7735_cmd_35), 0},
    {0x3A, st7735_cmd_3a, sizeof(st7735_cmd_3a), 0},
    {0x36, st7735_cmd_36, sizeof(st7735_cmd_36), 0},
    {0x29, NULL, 0, 0},  // Display on
    {0x2C, NULL, 0, 0},  // Memory write
};

static const led_strip_config_t bsp_strip_config = {
    .strip_gpio_num = GPIO_NUM_8,
    .max_leds = 4,
    .led_model = LED_MODEL_WS2812,
    .flags = {
        .invert_out = false
    }
};

static const led_strip_rmt_config_t bsp_rmt_config = {
    .clk_src = RMT_CLK_SRC_DEFAULT,
    .resolution_hz = 10 * 1000 * 1000,
    .flags = {
        .with_dma = false
    }
};

// Peppe: the Led the application notifies on every device state change. It
// drives the LED strip and lets the board react to the change too (clock).
class PeppeStateLed : public Led {
public:
    PeppeStateLed(ScannerLed* strip, std::function<void()> on_state_changed)
        : strip_(strip), on_state_changed_(std::move(on_state_changed))
    {
    }
    void OnStateChanged() override
    {
        strip_->OnStateChanged();
        on_state_changed_();
    }

private:
    ScannerLed* strip_;
    std::function<void()> on_state_changed_;
};

class EspHi : public WifiBoard {
private:
    Button boot_button_;
    Button audio_wake_button_;
    Button move_wake_button_;
    anim::EmojiWidget* display_ = nullptr;
    bool web_server_initialized_ = false;
    ScannerLed* led_ = nullptr;
    PeppeStateLed* state_led_ = nullptr;

    // Peppe: clock mode. A 3-second press of BOOT while Peppe rests toggles it
    // (see OnBootPressDown()).
    // A conversation hides the clock; it comes back kClockResumeMs after Peppe
    // is at rest again. The choice is kept in NVS ("clock_on", off by default),
    // so after a restart the clock comes back once Peppe is at rest. Only the
    // main task touches clock_wanted_ after construction.
    static constexpr uint16_t kClockLongPressMs = 3000;
    static constexpr int kClockResumeMs = 4000;
    bool clock_wanted_ = false;
    esp_timer_handle_t clock_resume_timer_ = nullptr;
    std::atomic<int> clock_style_{static_cast<int>(clock_face::kDefaultStyle)};

    // Peppe: display orientation, stored in NVS so that one firmware fits every
    // robot. Some batches have the screen mounted rotated by 180 degrees; for
    // those, "flip" inverts both mirror axes. The gap is where the 160x80 window
    // sits in the controller memory; it can be overridden in case the flipped
    // window does not line up. Set with POST /display on the Peppe server.
    struct DisplayOrientation {
        bool flip = false;
        int gap_x = 0;
        int gap_y = 24;
    };
    static constexpr const char* kDisplaySettings = "peppe";
    static constexpr int kMaxDisplayGap = 80;

    static DisplayOrientation LoadDisplayOrientation()
    {
        Settings settings(kDisplaySettings);
        DisplayOrientation orientation;
        orientation.flip = settings.GetBool("disp_flip", orientation.flip);
        orientation.gap_x = std::clamp<int>(settings.GetInt("disp_gap_x", orientation.gap_x), 0,
                                            kMaxDisplayGap);
        orientation.gap_y = std::clamp<int>(settings.GetInt("disp_gap_y", orientation.gap_y), 0,
                                            kMaxDisplayGap);
        return orientation;
    }

    // Peppe: scanner effect of the LED strip, on by default. Set with POST /led.
    static bool LoadLedScanner()
    {
        Settings settings(kDisplaySettings);
        return settings.GetBool("led_scanner", true);
    }

    // Peppe: clock style 1..4 (see clock_face::Style), 3 by default. Set with POST /clock.
    static int LoadClockStyle()
    {
        Settings settings(kDisplaySettings);
        int style = settings.GetInt("clock_style", static_cast<int>(clock_face::kDefaultStyle));
        if (style < clock_face::kFirstStyle || style > clock_face::kLastStyle) {
            style = static_cast<int>(clock_face::kDefaultStyle);
        }
        return style;
    }

    void ShowClock()
    {
        if (display_ == nullptr) {
            return;
        }
        display_->ShowClock([this](uint16_t* pixels, int width, int y_start, int y_end) {
            clock_face::Time time;
            rome_time::Now(time);
            clock_face::Paint(static_cast<clock_face::Style>(clock_style_.load()), time, pixels,
                              width, y_start, y_end);
        });
    }

    // Peppe: holding BOOT while Peppe rests.
    //   3 s   the clock is toggled (OnBootLongPress)
    //   10 s  "RESET WI-FI" and a countdown from 5 replace the screen, and the
    //         clock goes back to what it was before the press
    //   15 s  every saved Wi-Fi network is forgotten and Peppe restarts, in
    //         Wi-Fi setup since no network is left
    // Released during the countdown, nothing is erased. The hold is dropped if
    // Peppe stops resting. All of this runs on the main task.
    static constexpr int kWifiResetCountdownMs = 10000;
    static constexpr int kWifiResetHoldMs = 15000;
    static constexpr int kBootHoldTickMs = 200;
    esp_timer_handle_t boot_hold_timer_ = nullptr;
    int64_t boot_hold_start_us_ = 0;  // 0: no hold that started at rest
    bool boot_hold_toggled_clock_ = false;
    int boot_hold_shown_seconds_ = 0;  // number on screen, 0 while no countdown

    void OnBootPressDown(int64_t when_us)
    {
        CancelBootHold();
        if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle) {
            return;
        }
        if (boot_hold_timer_ == nullptr) {
            esp_timer_create_args_t args = {};
            args.callback = [](void* arg) {
                auto* self = static_cast<EspHi*>(arg);
                Application::GetInstance().Schedule([self]() { self->OnBootHoldTick(); });
            };
            args.arg = this;
            args.name = "boot_hold";
            if (esp_timer_create(&args, &boot_hold_timer_) != ESP_OK) {
                boot_hold_timer_ = nullptr;
                return;
            }
        }
        boot_hold_start_us_ = when_us;
        esp_timer_start_periodic(boot_hold_timer_, kBootHoldTickMs * 1000ULL);
    }

    // The 3-second press of BOOT.
    void OnBootLongPress()
    {
        if (boot_hold_start_us_ == 0 ||
            Application::GetInstance().GetDeviceState() != kDeviceStateIdle) {
            return;
        }
        SetClockMode(!clock_wanted_);
        boot_hold_toggled_clock_ = true;
    }

    void OnBootHoldTick()
    {
        if (boot_hold_start_us_ == 0) {
            return;
        }
        if (Application::GetInstance().GetDeviceState() != kDeviceStateIdle) {
            CancelBootHold();
            return;
        }
        int64_t held_ms = (esp_timer_get_time() - boot_hold_start_us_) / 1000;
        if (held_ms < kWifiResetCountdownMs) {
            return;
        }
        if (held_ms >= kWifiResetHoldMs) {
            esp_timer_stop(boot_hold_timer_);
            boot_hold_start_us_ = 0;
            ResetWifiFromButton();
            return;
        }
        if (boot_hold_toggled_clock_) {
            // The user is after the reset, not the clock: put it back.
            boot_hold_toggled_clock_ = false;
            SetClockMode(!clock_wanted_);
        }
        int seconds = static_cast<int>((kWifiResetHoldMs - held_ms + 999) / 1000);  // 5..1
        if (seconds != boot_hold_shown_seconds_ && display_ != nullptr) {
            if (boot_hold_shown_seconds_ == 0) {
                ESP_LOGW(TAG, "BOOT held: Wi-Fi reset countdown");
            }
            boot_hold_shown_seconds_ = seconds;
            display_->ShowNotice("RESET WI-FI", std::to_string(seconds));
        }
    }

    // On release, or when Peppe stops resting: stop, and undo the countdown screen.
    void CancelBootHold()
    {
        if (boot_hold_timer_ != nullptr) {
            esp_timer_stop(boot_hold_timer_);
        }
        bool countdown_shown = boot_hold_shown_seconds_ != 0;
        boot_hold_start_us_ = 0;
        boot_hold_toggled_clock_ = false;
        boot_hold_shown_seconds_ = 0;
        if (countdown_shown && display_ != nullptr) {
            ESP_LOGI(TAG, "Wi-Fi reset cancelled");
            display_->HideNotice();
            if (clock_wanted_ &&
                Application::GetInstance().GetDeviceState() == kDeviceStateIdle) {
                ShowClock();
            }
        }
    }

    // Forget the saved networks only: activation and settings stay.
    void ResetWifiFromButton()
    {
        ESP_LOGW(TAG, "BOOT held for 15 s: forgetting every Wi-Fi network, restarting");
        if (display_ != nullptr) {
            display_->ShowNotice("RESET WI-FI", "RIAVVIO");
        }
        SsidManager::GetInstance().Clear();
        RestartLater(1500);  // leave the screen up for a moment
    }

    // Main task: turn clock mode on or off and save the choice. At rest the
    // screen changes at once; otherwise the clock follows once Peppe rests.
    void SetClockMode(bool on)
    {
        clock_wanted_ = on;
        {
            Settings settings(kDisplaySettings, true);
            settings.SetBool("clock_on", on);
        }
        ESP_LOGI(TAG, "Clock mode %s", on ? "on" : "off");
        if (!on) {
            if (clock_resume_timer_ != nullptr) {
                esp_timer_stop(clock_resume_timer_);
            }
            if (display_ != nullptr) {
                display_->HideClock();
            }
        } else if (Application::GetInstance().GetDeviceState() == kDeviceStateIdle) {
            ShowClock();
        }
    }

    // Main task, on every device state change: hide the clock while Peppe is
    // busy, bring it back a few seconds after Peppe is at rest again.
    void OnDeviceStateChanged()
    {
        if (clock_resume_timer_ == nullptr) {
            esp_timer_create_args_t args = {};
            args.callback = [](void* arg) {
                auto* self = static_cast<EspHi*>(arg);
                Application::GetInstance().Schedule([self]() {
                    if (self->clock_wanted_ &&
                        Application::GetInstance().GetDeviceState() == kDeviceStateIdle) {
                        self->ShowClock();
                    }
                });
            };
            args.arg = this;
            args.name = "clock_resume";
            if (esp_timer_create(&args, &clock_resume_timer_) != ESP_OK) {
                clock_resume_timer_ = nullptr;
                return;
            }
        }
        esp_timer_stop(clock_resume_timer_);
        if (Application::GetInstance().GetDeviceState() == kDeviceStateIdle) {
            if (clock_wanted_ && display_ != nullptr && !display_->IsClockShown()) {
                esp_timer_start_once(clock_resume_timer_, kClockResumeMs * 1000ULL);
            }
        } else if (display_ != nullptr) {
            display_->HideClock();
        }
    }

    // Peppe: why the Wi-Fi station last failed or dropped, in words, for the
    // problem log. Written by the event loop task, read by the Wi-Fi tasks.
    static inline std::mutex wifi_problem_mutex_;
    static inline std::string last_wifi_problem_;

    static std::string DescribeWifiReason(uint8_t reason, const std::string& ssid, int8_t rssi)
    {
        char text[160];
        const char* what;
        switch (reason) {
        case WIFI_REASON_NO_AP_FOUND:
            what = "rete non trovata (spenta, troppo lontana o solo a 5 GHz)";
            break;
        case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
        case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
            what = "sicurezza non compatibile (forse solo WPA3)";
            break;
        case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
            what = "segnale troppo debole";
            break;
        case WIFI_REASON_AUTH_FAIL:
        case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_HANDSHAKE_TIMEOUT:
        case WIFI_REASON_MIC_FAILURE:
            what = "password errata?";
            break;
        case WIFI_REASON_ASSOC_FAIL:
        case WIFI_REASON_CONNECTION_FAIL:
        case WIFI_REASON_AUTH_EXPIRE:
            what = "il router ha rifiutato la connessione (pieno o filtro MAC?)";
            break;
        case WIFI_REASON_BEACON_TIMEOUT:
            what = "segnale perso";
            break;
        default:
            what = "connessione persa";
            break;
        }
        snprintf(text, sizeof(text), "Wi-Fi %s: %s (codice %u, segnale %d dBm)", ssid.c_str(),
                 what, reason, rssi);
        return text;
    }

    static void OnWifiDisconnected(void*, esp_event_base_t, int32_t, void* event_data)
    {
        auto* event = static_cast<wifi_event_sta_disconnected_t*>(event_data);
        if (event == nullptr || event->reason == WIFI_REASON_ASSOC_LEAVE) {
            return;  // we left on purpose (config mode, restart)
        }
        std::string ssid(reinterpret_cast<const char*>(event->ssid),
                         std::min<size_t>(event->ssid_len, sizeof(event->ssid)));
        std::string text = DescribeWifiReason(event->reason, ssid, event->rssi);
        {
            std::lock_guard<std::mutex> lock(wifi_problem_mutex_);
            last_wifi_problem_ = text;
        }
        problem_log::Record(text);
    }

    // Restart from a short-lived task, after delay_ms, so that the caller can
    // finish what it is doing first (e.g. send its HTTP reply).
    static void RestartLater(int delay_ms)
    {
        xTaskCreate(
            [](void* arg) {
                vTaskDelay(pdMS_TO_TICKS(reinterpret_cast<intptr_t>(arg)));
                esp_restart();
            },
            "peppe_restart", 2048, reinterpret_cast<void*>(static_cast<intptr_t>(delay_ms)), 5,
            nullptr);
    }

    // Peppe: restart on its own at the end of the first Wi-Fi setup.
    //
    // The config AP's POST /submit tests the credentials and saves them, but the
    // robot stays in config mode until someone calls POST /exit. The browser
    // page does that, the mobile app does not, so the robot had to be switched
    // off and on again. When config mode starts with no network saved, poll the
    // saved list (from NVS, which is safe across tasks) and restart once the
    // first network appears. Later reconfigurations are left as they are.
    static constexpr int kFirstSetupPollMs = 1000;
    static constexpr int kFirstSetupRestartDelayMs = 2000;  // let /submit reply first
    esp_timer_handle_t first_setup_timer_ = nullptr;

    static bool HasSavedWifi()
    {
        Settings settings("wifi");  // SsidManager's namespace; "ssid" is the first entry
        return !settings.GetString("ssid").empty();
    }

    void WatchFirstWifiSetup()
    {
        if (first_setup_timer_ != nullptr || HasSavedWifi()) {
            return;
        }
        esp_timer_create_args_t args = {};
        args.callback = [](void* arg) {
            auto* self = static_cast<EspHi*>(arg);
            if (!HasSavedWifi()) {
                return;
            }
            esp_timer_stop(self->first_setup_timer_);
            ESP_LOGI(TAG, "First Wi-Fi network saved, restarting");
            RestartLater(kFirstSetupRestartDelayMs);
        };
        args.arg = this;
        args.name = "first_setup";
        if (esp_timer_create(&args, &first_setup_timer_) != ESP_OK) {
            first_setup_timer_ = nullptr;
            return;
        }
        esp_timer_start_periodic(first_setup_timer_, kFirstSetupPollMs * 1000ULL);
        ESP_LOGI(TAG, "No Wi-Fi network saved: will restart after the first setup");
    }

    // Peppe: restart after every successful setup, not only the first one.
    //
    // A robot with saved networks enters config mode when none of them can be
    // reached (e.g. at a demo). The NVS poll above does not fire then, because
    // the saved list was not empty. In config mode the station only gets an IP
    // while /submit tests new credentials, and /submit saves them right after,
    // so an IP in config mode means the setup worked: restart shortly after,
    // unless config mode was left meanwhile (the browser page calls /exit).
    static constexpr int kSetupRestartDelayMs = 3000;  // /submit saves and replies first
    static inline std::atomic<bool> in_config_mode_{false};
    static inline std::atomic<bool> setup_restart_pending_{false};

    static void OnStaGotIp(void*, esp_event_base_t, int32_t, void*)
    {
        if (!in_config_mode_ || setup_restart_pending_.exchange(true)) {
            return;
        }
        ESP_LOGI(TAG, "Wi-Fi setup succeeded in config mode, restarting");
        xTaskCreate(
            [](void*) {
                vTaskDelay(pdMS_TO_TICKS(kSetupRestartDelayMs));
                if (in_config_mode_ && HasSavedWifi()) {
                    esp_restart();
                }
                setup_restart_pending_ = false;
                vTaskDelete(nullptr);
            },
            "peppe_setup", 2048, nullptr, 5, nullptr);
    }

#ifdef CONFIG_ESP_HI_WEB_CONTROL_ENABLED
    // Peppe: in-memory log, readable with GET http://<ip>:8080/log.
    //
    // This board has no usable console: CONFIG_ESP_CONSOLE_NONE is set and the
    // USB-C connector is taken by the servos once the body is attached. The
    // last few kB of log are kept in RAM so that problems can be diagnosed over
    // Wi-Fi instead of taking the robot apart.
    static constexpr size_t kLogSize = 4096;
    static inline char log_buffer_[kLogSize];
    static inline size_t log_head_ = 0;      // next write position
    static inline bool log_wrapped_ = false;
    static inline portMUX_TYPE log_lock_ = portMUX_INITIALIZER_UNLOCKED;

    static int LogVprintf(const char* format, va_list args)
    {
        char line[160];
        int len = vsnprintf(line, sizeof(line), format, args);
        if (len <= 0) {
            return len;
        }
        size_t count = std::min(static_cast<size_t>(len), sizeof(line) - 1);
        portENTER_CRITICAL(&log_lock_);
        for (size_t i = 0; i < count; i++) {
            log_buffer_[log_head_] = line[i];
            if (++log_head_ == kLogSize) {
                log_head_ = 0;
                log_wrapped_ = true;
            }
        }
        portEXIT_CRITICAL(&log_lock_);
        return len;
    }

    static esp_err_t LogHandler(httpd_req_t* req)
    {
        // Snapshot under the lock, then send without it.
        std::string snapshot;
        snapshot.resize(kLogSize);
        size_t size = 0;
        portENTER_CRITICAL(&log_lock_);
        if (log_wrapped_) {
            memcpy(snapshot.data(), log_buffer_ + log_head_, kLogSize - log_head_);
            memcpy(snapshot.data() + kLogSize - log_head_, log_buffer_, log_head_);
            size = kLogSize;
        } else {
            memcpy(snapshot.data(), log_buffer_, log_head_);
            size = log_head_;
        }
        portEXIT_CRITICAL(&log_lock_);
        httpd_resp_set_type(req, "text/plain; charset=utf-8");
        return httpd_resp_send(req, snapshot.data(), size);
    }

    // Peppe: firmware version and MAC address, GET http://<ip>:8080/version.
    //
    // The mobile app compares the version with the latest release published on
    // the portal, to tell the user when an update is available. It is
    // CONFIG_APP_PROJECT_VER from this board's config.json. The MAC is the
    // Wi-Fi station one, the same the device sends to the server as Device-Id,
    // e.g. {"version":"1.0.0","mac":"a0:b1:c2:d3:e4:f5"}.
    static esp_err_t VersionHandler(httpd_req_t* req)
    {
        char reply[96];
        snprintf(reply, sizeof(reply), "{\"version\":\"%s\",\"mac\":\"%s\"}",
                 esp_app_get_description()->version, SystemInfo::GetMacAddress().c_str());
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, reply);
    }

    // Peppe: display orientation.
    //   GET  /display                          {"flip":false,"gap_x":0,"gap_y":24}
    //   POST /display?flip=1[&gap_x=N&gap_y=N] saves it and restarts the robot
    // Parameters left out keep their current value.
    static esp_err_t SendDisplayOrientation(httpd_req_t* req, const DisplayOrientation& orientation)
    {
        char reply[64];
        snprintf(reply, sizeof(reply), "{\"flip\":%s,\"gap_x\":%d,\"gap_y\":%d}",
                 orientation.flip ? "true" : "false", orientation.gap_x, orientation.gap_y);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, reply);
    }

    static esp_err_t DisplayGetHandler(httpd_req_t* req)
    {
        return SendDisplayOrientation(req, LoadDisplayOrientation());
    }

    static esp_err_t DisplaySetHandler(httpd_req_t* req)
    {
        DisplayOrientation orientation = LoadDisplayOrientation();
        int flip = QueryInt(req, "flip", orientation.flip ? 1 : 0);
        int gap_x = QueryInt(req, "gap_x", orientation.gap_x);
        int gap_y = QueryInt(req, "gap_y", orientation.gap_y);
        if ((flip != 0 && flip != 1) || gap_x < 0 || gap_x > kMaxDisplayGap || gap_y < 0 ||
            gap_y > kMaxDisplayGap) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"value\"}");
        }
        orientation.flip = flip == 1;
        orientation.gap_x = gap_x;
        orientation.gap_y = gap_y;
        {
            Settings settings(kDisplaySettings, true);
            settings.SetBool("disp_flip", orientation.flip);
            settings.SetInt("disp_gap_x", orientation.gap_x);
            settings.SetInt("disp_gap_y", orientation.gap_y);
        }  // committed to NVS when settings goes out of scope
        ESP_LOGI(TAG, "Display orientation saved: flip=%d gap=%d,%d, restarting",
                 orientation.flip, orientation.gap_x, orientation.gap_y);
        esp_err_t err = SendDisplayOrientation(req, orientation);
        // The panel is configured once at boot: restart once the reply is out.
        RestartLater(500);
        return err;
    }

    // Peppe: last problem met (Wi-Fi, internet, server), kept across restarts.
    //   GET  /problem          {"boot":14,"problem":{"boot":12,"time":"29/11 18:42","text":"..."}}
    //   POST /problem?clear=1  forgets it
    static esp_err_t ProblemGetHandler(httpd_req_t* req)
    {
        std::string json = problem_log::ToJson();
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, json.c_str());
    }

    static esp_err_t ProblemClearHandler(httpd_req_t* req)
    {
        if (QueryInt(req, "clear", 0) != 1) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"value\"}");
        }
        problem_log::Clear();
        return ProblemGetHandler(req);
    }

    // Peppe: saved Wi-Fi networks and memory reset, for the mobile app.
    //   GET  /wifi                               {"current":"Casa","networks":["Casa","Scuola"]}
    //   POST /wifi/delete?ssid=<name>&mac=<mac>  forgets one network (no restart)
    //   POST /reset?what=wifi&mac=<mac>          forgets every network, restarts in setup
    //   POST /reset?what=all&mac=<mac>           everything but activation and display rotation
    //   POST /reset/activation?mac=<mac>         only the XiaoZhi activation
    // Passwords are never sent. The changes need the robot's MAC (from GET
    // /version, colons optional), so that a request meant for another robot on
    // the same network cannot wipe this one.
    static esp_err_t SendJson(httpd_req_t* req, const char* status, const char* body)
    {
        httpd_resp_set_status(req, status);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, body);
    }

    static std::string UrlDecode(const char* text)
    {
        std::string out;
        for (const char* p = text; *p != '\0'; p++) {
            if (*p == '+') {
                out += ' ';
            } else if (*p == '%' && isxdigit(static_cast<unsigned char>(p[1])) &&
                       isxdigit(static_cast<unsigned char>(p[2]))) {
                char hex[3] = {p[1], p[2], '\0'};
                out += static_cast<char>(strtol(hex, nullptr, 16));
                p += 2;
            } else {
                out += *p;
            }
        }
        return out;
    }

    // An SSID is at most 32 bytes, i.e. 96 characters once percent-encoded.
    static std::string QueryString(httpd_req_t* req, const char* key)
    {
        char query[256];
        char value[100];
        if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
            httpd_query_key_value(query, key, value, sizeof(value)) != ESP_OK) {
            return "";
        }
        return UrlDecode(value);
    }

    static std::string MacDigits(const std::string& mac)
    {
        std::string digits;
        for (char c : mac) {
            if (isxdigit(static_cast<unsigned char>(c))) {
                digits += static_cast<char>(tolower(static_cast<unsigned char>(c)));
            }
        }
        return digits;
    }

    static bool MacMatches(httpd_req_t* req)
    {
        std::string given = MacDigits(QueryString(req, "mac"));
        return given.size() == 12 && given == MacDigits(SystemInfo::GetMacAddress());
    }

    static esp_err_t WifiListHandler(httpd_req_t* req)
    {
        cJSON* root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "current", WifiManager::GetInstance().GetSsid().c_str());
        cJSON* networks = cJSON_AddArrayToObject(root, "networks");
        // Read from NVS rather than SsidManager's list, which the Wi-Fi tasks own.
        Settings settings("wifi");
        for (int i = 0; i < 10; i++) {  // SsidManager keeps at most 10
            std::string key = i == 0 ? "ssid" : "ssid" + std::to_string(i);
            std::string ssid = settings.GetString(key);
            if (!ssid.empty()) {
                cJSON_AddItemToArray(networks, cJSON_CreateString(ssid.c_str()));
            }
        }
        char* printed = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (printed == nullptr) {
            return SendJson(req, "500 Internal Server Error", "{\"ok\":false}");
        }
        esp_err_t err = SendJson(req, "200 OK", printed);
        cJSON_free(printed);
        return err;
    }

    static esp_err_t WifiDeleteHandler(httpd_req_t* req)
    {
        if (!MacMatches(req)) {
            return SendJson(req, "403 Forbidden", "{\"ok\":false,\"error\":\"mac\"}");
        }
        std::string ssid = QueryString(req, "ssid");
        auto& manager = SsidManager::GetInstance();
        const auto& list = manager.GetSsidList();
        for (size_t i = 0; i < list.size(); i++) {
            if (!ssid.empty() && list[i].ssid == ssid) {
                manager.RemoveSsid(static_cast<int>(i));  // as the setup page's /saved/delete
                ESP_LOGI(TAG, "Wi-Fi network forgotten: %s", ssid.c_str());
                return WifiListHandler(req);
            }
        }
        return SendJson(req, "404 Not Found", "{\"ok\":false,\"error\":\"ssid\"}");
    }

    // NVS namespaces that hold the XiaoZhi activation: "board" has the uuid the
    // robot sends as Client-Id, "mqtt" and "websocket" the connection data the
    // server hands out once the robot is activated. "phy" is the radio
    // calibration and is never erased.
    static bool IsActivationNamespace(const char* name)
    {
        return strcmp(name, "board") == 0 || strcmp(name, "mqtt") == 0 ||
               strcmp(name, "websocket") == 0;
    }

    // Erase every NVS namespace for which erase(name) is true.
    static void EraseNamespaces(bool (*erase)(const char* name))
    {
        std::vector<std::string> namespaces;
        nvs_iterator_t it = nullptr;
        esp_err_t err = nvs_entry_find(NVS_DEFAULT_PART_NAME, nullptr, NVS_TYPE_ANY, &it);
        while (err == ESP_OK) {
            nvs_entry_info_t info;
            nvs_entry_info(it, &info);
            if (strcmp(info.namespace_name, "phy") != 0 && erase(info.namespace_name) &&
                std::find(namespaces.begin(), namespaces.end(), info.namespace_name) ==
                    namespaces.end()) {
                namespaces.push_back(info.namespace_name);
            }
            err = nvs_entry_next(&it);
        }
        nvs_release_iterator(it);
        for (const auto& name : namespaces) {
            nvs_handle_t handle;
            if (nvs_open(name.c_str(), NVS_READWRITE, &handle) == ESP_OK) {
                nvs_erase_all(handle);
                nvs_commit(handle);
                nvs_close(handle);
                ESP_LOGI(TAG, "Erased NVS namespace %s", name.c_str());
            }
        }
    }

    // Everything but the activation, then the display rotation is put back: on
    // robots whose panel is mounted upside down, a wiped rotation would show
    // everything upside down.
    static void EraseMemoryKeepingActivationAndDisplay()
    {
        DisplayOrientation orientation = LoadDisplayOrientation();
        // Empty the in-memory Wi-Fi list first, so that nothing writes it back.
        SsidManager::GetInstance().Clear();
        EraseNamespaces([](const char* name) { return !IsActivationNamespace(name); });
        Settings settings(kDisplaySettings, true);
        settings.SetBool("disp_flip", orientation.flip);
        settings.SetInt("disp_gap_x", orientation.gap_x);
        settings.SetInt("disp_gap_y", orientation.gap_y);
    }

    static esp_err_t ResetHandler(httpd_req_t* req)
    {
        if (!MacMatches(req)) {
            return SendJson(req, "403 Forbidden", "{\"ok\":false,\"error\":\"mac\"}");
        }
        std::string what = QueryString(req, "what");
        if (what == "wifi") {
            SsidManager::GetInstance().Clear();
            ESP_LOGW(TAG, "Reset: every Wi-Fi network forgotten, restarting");
        } else if (what == "all") {
            EraseMemoryKeepingActivationAndDisplay();
            ESP_LOGW(TAG, "Reset: memory erased (activation and display kept), restarting");
        } else {
            return SendJson(req, "400 Bad Request", "{\"ok\":false,\"error\":\"what\"}");
        }
        esp_err_t err = SendJson(req, "200 OK", "{\"ok\":true,\"restart\":true}");
        RestartLater(1000);
        return err;
    }

    // Only the activation: a new uuid is generated at the next boot and the
    // server connection data is asked for again. Wi-Fi and settings are kept.
    static esp_err_t ResetActivationHandler(httpd_req_t* req)
    {
        if (!MacMatches(req)) {
            return SendJson(req, "403 Forbidden", "{\"ok\":false,\"error\":\"mac\"}");
        }
        EraseNamespaces(IsActivationNamespace);
        ESP_LOGW(TAG, "Reset: activation erased, restarting");
        esp_err_t err = SendJson(req, "200 OK", "{\"ok\":true,\"restart\":true}");
        RestartLater(1000);
        return err;
    }

    // Peppe: clock mode and style.
    //   GET  /clock                     {"on":false,"style":3}
    //   POST /clock?on=0|1&style=1..4   either or both; saved, applied at once
    // on=1 shows the clock while Peppe rests (as the 3-second press of BOOT).
    // Styles: 1 classic, 2 red LED, 3 colourful (default), 4 calendar.
    static esp_err_t SendClockSettings(httpd_req_t* req, bool on, int style)
    {
        char reply[40];
        snprintf(reply, sizeof(reply), "{\"on\":%s,\"style\":%d}", on ? "true" : "false", style);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, reply);
    }

    static esp_err_t ClockGetHandler(httpd_req_t* req)
    {
        bool on = Settings(kDisplaySettings).GetBool("clock_on", false);
        return SendClockSettings(req, on, LoadClockStyle());
    }

    static esp_err_t ClockSetHandler(httpd_req_t* req)
    {
        int on = QueryInt(req, "on", -1);
        int style = QueryInt(req, "style", -1);
        bool style_ok = style >= clock_face::kFirstStyle && style <= clock_face::kLastStyle;
        if ((on != -1 && on != 0 && on != 1) || (style != -1 && !style_ok) ||
            (on == -1 && style == -1)) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"value\"}");
        }
        auto& self = static_cast<EspHi&>(Board::GetInstance());
        if (style_ok) {
            {
                Settings settings(kDisplaySettings, true);
                settings.SetInt("clock_style", style);
            }
            self.clock_style_ = style;
            ESP_LOGI(TAG, "Clock style %d", style);
        }
        bool new_on = Settings(kDisplaySettings).GetBool("clock_on", false);
        if (on != -1) {
            new_on = on == 1;
            // clock_wanted_ belongs to the main task.
            Application::GetInstance().Schedule([&self, new_on]() { self.SetClockMode(new_on); });
        }
        return SendClockSettings(req, new_on, self.clock_style_.load());
    }

    // Peppe: LED strip scanner effect (red while listening, green while speaking).
    //   GET  /led             {"scanner":true}
    //   POST /led?scanner=0|1 saves it and applies it at once, no restart
    static esp_err_t SendLedSettings(httpd_req_t* req, bool scanner)
    {
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, scanner ? "{\"scanner\":true}" : "{\"scanner\":false}");
    }

    static esp_err_t LedGetHandler(httpd_req_t* req)
    {
        return SendLedSettings(req, LoadLedScanner());
    }

    static esp_err_t LedSetHandler(httpd_req_t* req)
    {
        int scanner = QueryInt(req, "scanner", -1);
        if (scanner != 0 && scanner != 1) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"value\"}");
        }
        {
            Settings settings(kDisplaySettings, true);
            settings.SetBool("led_scanner", scanner == 1);
        }
        auto* led = static_cast<EspHi&>(Board::GetInstance()).led_;
        if (led != nullptr) {
            led->SetScannerEnabled(scanner == 1);
        }
        ESP_LOGI(TAG, "LED scanner %s", scanner == 1 ? "on" : "off");
        return SendLedSettings(req, scanner == 1);
    }

    // Peppe: speaker volume, the same setting as "alza il volume" by voice.
    //   GET  /volume              {"volume":70}
    //   POST /volume?value=0..100 applied at once and saved, no restart
    static esp_err_t SendVolume(httpd_req_t* req, int volume)
    {
        char reply[24];
        snprintf(reply, sizeof(reply), "{\"volume\":%d}", volume);
        httpd_resp_set_type(req, "application/json");
        return httpd_resp_sendstr(req, reply);
    }

    static esp_err_t VolumeGetHandler(httpd_req_t* req)
    {
        return SendVolume(req, Board::GetInstance().GetAudioCodec()->output_volume());
    }

    static esp_err_t VolumeSetHandler(httpd_req_t* req)
    {
        int volume = QueryInt(req, "value", -1);
        if (volume < 0 || volume > 100) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"value\"}");
        }
        // The voice command changes it from the main task: do the same.
        Application::GetInstance().Schedule(
            [volume]() { Board::GetInstance().GetAudioCodec()->SetOutputVolume(volume); });
        return SendVolume(req, volume);
    }

    // Peppe: "speak through the assistant" endpoint.
    //
    // POST http://<ip>:8080/speak with a body made of Opus packets, each one
    // preceded by its length as a big-endian uint16. The packets are sent to
    // the assistant in place of the microphone, as one push-to-talk utterance,
    // so the reply is spoken with the usual voice. The protocol also has a
    // text message ("listen"/"detect"), but the server only accepts it for
    // wake words and rejects anything longer than about 30 characters.
    //
    //
    // A client should first call POST /speak/begin (empty body), which opens
    // the audio channel and answers only once the server is listening, and
    // send the audio after that. Posting to /speak directly also works, but
    // then the audio travels while the channel is still being opened: unread
    // data sitting in the socket holds the few Wi-Fi RX buffers this board
    // has, and the server hello may no longer get in.
    //
    // Query parameters, all optional, meant for tuning without reflashing:
    //   fd    frame duration of each packet in ms (default 60)
    //   sr    sample rate in Hz (default 16000)
    //   pace  delay between packets in ms (default fd / 2)
    static int QueryInt(httpd_req_t* req, const char* key, int fallback)
    {
        char query[64];
        char value[12];
        if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK &&
            httpd_query_key_value(query, key, value, sizeof(value)) == ESP_OK) {
            return atoi(value);
        }
        return fallback;
    }

    static bool RecvAll(httpd_req_t* req, uint8_t* data, size_t size)
    {
        size_t received = 0;
        while (received < size) {
            int ret = httpd_req_recv(req, reinterpret_cast<char*>(data) + received, size - received);
            if (ret == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            if (ret <= 0) {
                return false;
            }
            received += ret;
        }
        return true;
    }

    // Opens the conversation for an injected utterance. On failure the error
    // response has already been sent and ESP_ERR_INVALID_STATE is returned.
    static esp_err_t BeginSpeech(httpd_req_t* req)
    {
        auto& app = Application::GetInstance();
        httpd_resp_set_type(req, "application/json");
        if (!app.BeginInjectedSpeech()) {
            httpd_resp_set_status(req, "409 Conflict");
            httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"busy\"}");
            return ESP_ERR_INVALID_STATE;
        }
        if (!app.WaitInjectedSpeechReady(15000)) {
            app.EndInjectedSpeech();
            httpd_resp_set_status(req, "504 Gateway Timeout");
            httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"server\"}");
            return ESP_ERR_INVALID_STATE;
        }
        return ESP_OK;
    }

    static esp_err_t SpeakBeginHandler(httpd_req_t* req)
    {
        if (BeginSpeech(req) != ESP_OK) {
            return ESP_OK;
        }
        return httpd_resp_sendstr(req, "{\"ok\":true}");
    }

    static esp_err_t SpeakHandler(httpd_req_t* req)
    {
        static constexpr size_t kMaxBody = 256 * 1024;
        static constexpr size_t kMaxPacket = 1275 * 3 + 16;  // three Opus frames

        httpd_resp_set_type(req, "application/json");
        if (req->content_len < 3 || req->content_len > kMaxBody) {
            httpd_resp_set_status(req, "400 Bad Request");
            return httpd_resp_sendstr(req, "{\"ok\":false,\"error\":\"length\"}");
        }

        int frame_duration = QueryInt(req, "fd", 60);
        int sample_rate = QueryInt(req, "sr", 16000);
        int pace = QueryInt(req, "pace", frame_duration / 2);

        auto& app = Application::GetInstance();
        // Already begun through /speak/begin? Then go straight to the audio.
        if (!app.IsInjectedSpeechReady()) {
            esp_err_t err = BeginSpeech(req);
            if (err != ESP_OK) {
                return err == ESP_ERR_INVALID_STATE ? ESP_OK : err;
            }
        }

        size_t remaining = req->content_len;
        int packets = 0;
        bool ok = true;
        while (remaining > 2) {
            uint8_t header[2];
            if (!RecvAll(req, header, sizeof(header))) {
                ok = false;
                break;
            }
            remaining -= 2;
            size_t length = (header[0] << 8) | header[1];
            if (length == 0 || length > kMaxPacket || length > remaining) {
                ok = false;
                break;
            }
            auto packet = std::make_unique<AudioStreamPacket>();
            packet->sample_rate = sample_rate;
            packet->frame_duration = frame_duration;
            packet->payload.resize(length);
            if (!RecvAll(req, packet->payload.data(), length)) {
                ok = false;
                break;
            }
            remaining -= length;
            if (!app.SendInjectedAudio(std::move(packet))) {
                ok = false;
                break;
            }
            packets++;
            if (pace > 0) {
                vTaskDelay(pdMS_TO_TICKS(pace));
            }
        }
        app.EndInjectedSpeech();
        ESP_LOGI(TAG, "Injected speech: %d packets, ok=%d", packets, ok);

        if (!ok) {
            // The connection is in an unknown state: let httpd close it.
            return ESP_FAIL;
        }
        char reply[48];
        snprintf(reply, sizeof(reply), "{\"ok\":true,\"packets\":%d}", packets);
        return httpd_resp_sendstr(req, reply);
    }

    // Peppe's own HTTP server, on port 8080: POST /speak/begin, POST /speak,
    // GET /log, GET /version, GET/POST /display, GET/POST /led, GET/POST /volume,
    // GET/POST /clock, GET/POST /problem, GET /wifi, POST /wifi/delete and POST /reset.
    //
    // It is separate from the web control server on port 80 because that one
    // keeps its handle private inside the servo_dog_ctrl managed component, so
    // no handler can be added to it from here.
    static void StartPeppeServer()
    {
        httpd_config_t config = HTTPD_DEFAULT_CONFIG();
        config.server_port = 8080;
        config.ctrl_port = 32769;  // the web control server already owns the default one
        config.stack_size = 6144;
        config.max_open_sockets = 2;
        config.max_uri_handlers = 20;
        config.lru_purge_enable = true;

        httpd_handle_t server = nullptr;
        esp_err_t err = httpd_start(&server, &config);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to start Peppe server: %d", err);
            return;
        }
        static const httpd_uri_t log_uri = {
            .uri = "/log",
            .method = HTTP_GET,
            .handler = LogHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &log_uri);
        static const httpd_uri_t version_uri = {
            .uri = "/version",
            .method = HTTP_GET,
            .handler = VersionHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &version_uri);
        static const httpd_uri_t display_get_uri = {
            .uri = "/display",
            .method = HTTP_GET,
            .handler = DisplayGetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &display_get_uri);
        static const httpd_uri_t display_set_uri = {
            .uri = "/display",
            .method = HTTP_POST,
            .handler = DisplaySetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &display_set_uri);
        static const httpd_uri_t led_get_uri = {
            .uri = "/led",
            .method = HTTP_GET,
            .handler = LedGetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &led_get_uri);
        static const httpd_uri_t led_set_uri = {
            .uri = "/led",
            .method = HTTP_POST,
            .handler = LedSetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &led_set_uri);
        static const httpd_uri_t volume_get_uri = {
            .uri = "/volume",
            .method = HTTP_GET,
            .handler = VolumeGetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &volume_get_uri);
        static const httpd_uri_t volume_set_uri = {
            .uri = "/volume",
            .method = HTTP_POST,
            .handler = VolumeSetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &volume_set_uri);
        static const httpd_uri_t clock_get_uri = {
            .uri = "/clock",
            .method = HTTP_GET,
            .handler = ClockGetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &clock_get_uri);
        static const httpd_uri_t clock_set_uri = {
            .uri = "/clock",
            .method = HTTP_POST,
            .handler = ClockSetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &clock_set_uri);
        static const httpd_uri_t problem_get_uri = {
            .uri = "/problem",
            .method = HTTP_GET,
            .handler = ProblemGetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &problem_get_uri);
        static const httpd_uri_t problem_clear_uri = {
            .uri = "/problem",
            .method = HTTP_POST,
            .handler = ProblemClearHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &problem_clear_uri);
        static const httpd_uri_t wifi_list_uri = {
            .uri = "/wifi",
            .method = HTTP_GET,
            .handler = WifiListHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &wifi_list_uri);
        static const httpd_uri_t wifi_delete_uri = {
            .uri = "/wifi/delete",
            .method = HTTP_POST,
            .handler = WifiDeleteHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &wifi_delete_uri);
        static const httpd_uri_t reset_uri = {
            .uri = "/reset",
            .method = HTTP_POST,
            .handler = ResetHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &reset_uri);
        static const httpd_uri_t reset_activation_uri = {
            .uri = "/reset/activation",
            .method = HTTP_POST,
            .handler = ResetActivationHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &reset_activation_uri);
        static const httpd_uri_t speak_uri = {
            .uri = "/speak",
            .method = HTTP_POST,
            .handler = SpeakHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &speak_uri);
        static const httpd_uri_t speak_begin_uri = {
            .uri = "/speak/begin",
            .method = HTTP_POST,
            .handler = SpeakBeginHandler,
            .user_ctx = nullptr,
        };
        httpd_register_uri_handler(server, &speak_begin_uri);
        ESP_LOGI(TAG, "Peppe server listening on port 8080");
    }

    static void wifi_event_handler(void* arg, esp_event_base_t event_base,
                                 int32_t event_id, void* event_data)
    {
        if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {

            xTaskCreate(
                [](void* arg) {
                    EspHi* instance = static_cast<EspHi*>(arg);
                    
                    vTaskDelay(5000 / portTICK_PERIOD_MS);

                    if (!instance->web_server_initialized_) {
                        ESP_LOGI(TAG, "WiFi connected, init web control server");
                        esp_err_t err = esp_hi_web_control_server_init();
                        if (err != ESP_OK) {
                            ESP_LOGE(TAG, "Failed to initialize web control server: %d", err);
                        } else {
                            ESP_LOGI(TAG, "Web control server initialized");
                            instance->web_server_initialized_ = true;
                            StartPeppeServer();
                        }
                    }

                    vTaskDelete(NULL);
                },
                "web_server_init",
                1024 * 10, arg, 5, nullptr);
        }
    }
#endif //CONFIG_ESP_HI_WEB_CONTROL_ENABLED

    void HandleMoveWakePressDown(int64_t current_time, int64_t &last_trigger_time, int &gesture_state)
    {
        int64_t interval = last_trigger_time == 0 ? 0 : current_time - last_trigger_time;
        last_trigger_time = current_time;

        if (interval > 1000) {
            gesture_state = 0;
        } else {
            switch (gesture_state) {
            case 0:
                break;
            case 1:
                if (interval > 300) {
                    gesture_state = 2;
                }
                break;
            case 2:
                if (interval > 100) {
                    gesture_state = 0;
                }
                break;
            }
        }
    }

    void HandleMoveWakePressUp(int64_t current_time, int64_t &last_trigger_time, int &gesture_state)
    {
        int64_t interval = current_time - last_trigger_time;

        if (interval > 1000) {
            gesture_state = 0;
        } else {
            switch (gesture_state) {
            case 0:
                if (interval > 300) {
                    gesture_state = 1;
                }
                break;
            case 1:
                break;
            case 2:
                if (interval < 100) {
                    ESP_LOGI(TAG, "gesture detected");
                    gesture_state = 0;
                    auto &app = Application::GetInstance();
                    app.ToggleChatState();
                }
                break;
            }
        }
    }

    void InitializeButtons()
    {
        static int64_t last_trigger_time = 0;
        static int gesture_state = 0;  // 0: init, 1: wait second long interval, 2: wait oscillation

        boot_button_.OnClick([this]() {
            auto &app = Application::GetInstance();
            // During startup (before connected), pressing BOOT button enters Wi-Fi config mode without reboot
            if (app.GetDeviceState() == kDeviceStateStarting) {
                EnterWifiConfigMode();
                return;
            }
            app.ToggleChatState();
        });

        // Peppe: holding BOOT while at rest, see OnBootPressDown().
        boot_button_.OnPressDown([this]() {
            int64_t now = esp_timer_get_time();
            Application::GetInstance().Schedule([this, now]() { OnBootPressDown(now); });
        });
        boot_button_.OnLongPress([this]() {
            Application::GetInstance().Schedule([this]() { OnBootLongPress(); });
        });
        boot_button_.OnPressUp([this]() {
            Application::GetInstance().Schedule([this]() { CancelBootHold(); });
        });

        audio_wake_button_.OnPressDown([this]() {
        });

        audio_wake_button_.OnPressUp([this]() {
        });

        move_wake_button_.OnPressDown([this]() {
            int64_t current_time = esp_timer_get_time() / 1000;
            HandleMoveWakePressDown(current_time, last_trigger_time, gesture_state);
        });

        move_wake_button_.OnPressUp([this]() {
            int64_t current_time = esp_timer_get_time() / 1000;
            HandleMoveWakePressUp(current_time, last_trigger_time, gesture_state);
        });
    }
    
    void InitializeLed() {
        ESP_LOGI(TAG, "BLINK_GPIO setting %d", bsp_strip_config.strip_gpio_num);

        led_strip_handle_t strip = nullptr;
        ESP_ERROR_CHECK(led_strip_new_rmt_device(&bsp_strip_config, &bsp_rmt_config, &strip));
        led_ = new ScannerLed(strip);  // starts with the strip off
        led_->SetScannerEnabled(LoadLedScanner());
        state_led_ = new PeppeStateLed(led_, [this]() { OnDeviceStateChanged(); });
        clock_style_ = LoadClockStyle();
        clock_wanted_ = Settings(kDisplaySettings).GetBool("clock_on", false);
    }

    void InitializeIot()
    {
        ESP_LOGI(TAG, "Initialize Iot");
        problem_log::Init();
        InitializeLed();

        // The default event loop may already exist; either way it is there after this.
        esp_event_loop_create_default();
        esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_DISCONNECTED, &OnWifiDisconnected,
                                   nullptr);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &OnStaGotIp, nullptr);

#ifdef CONFIG_ESP_HI_WEB_CONTROL_ENABLED
        esp_event_loop_create_default();
        ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, WIFI_EVENT_STA_CONNECTED,
                                                 &wifi_event_handler, this));
#endif //CONFIG_ESP_HI_WEB_CONTROL_ENABLED
    }

    void InitializeSpi()
    {
        spi_bus_config_t buscfg = {};
        buscfg.mosi_io_num = DISPLAY_MOSI_PIN;
        buscfg.miso_io_num = GPIO_NUM_NC;
        buscfg.sclk_io_num = DISPLAY_CLK_PIN;
        buscfg.quadwp_io_num = GPIO_NUM_NC;
        buscfg.quadhd_io_num = GPIO_NUM_NC;
        // Full-frame clear + emoji strips need room for one landscape row band.
        buscfg.max_transfer_sz = DISPLAY_WIDTH * DISPLAY_HEIGHT * sizeof(uint16_t);
        ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO));
    }

    void InitializeLcdDisplay()
    {
        esp_lcd_panel_io_handle_t panel_io = nullptr;
        esp_lcd_panel_handle_t panel = nullptr;

        // 液晶屏控制IO初始化
        ESP_LOGD(TAG, "Install panel IO");
        esp_lcd_panel_io_spi_config_t io_config = {};
        io_config.cs_gpio_num = DISPLAY_CS_PIN;
        io_config.dc_gpio_num = DISPLAY_DC_PIN;
        io_config.spi_mode = DISPLAY_SPI_MODE;
        io_config.pclk_hz = 40 * 1000 * 1000;
        io_config.trans_queue_depth = 10;
        io_config.lcd_cmd_bits = 8;
        io_config.lcd_param_bits = 8;
        ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(SPI2_HOST, &io_config, &panel_io));

        // 初始化液晶屏驱动芯片
        ESP_LOGD(TAG, "Install LCD driver");
        static const ili9341_vendor_config_t vendor_config = {
            .init_cmds = vendor_specific_init,
            .init_cmds_size = sizeof(vendor_specific_init) / sizeof(ili9341_lcd_init_cmd_t),
        };

        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = DISPLAY_RST_PIN;
        panel_config.rgb_ele_order = DISPLAY_RGB_ORDER;
        panel_config.bits_per_pixel = 16;
        panel_config.vendor_config = (void*)&vendor_config;
        ESP_ERROR_CHECK(esp_lcd_new_panel_ili9341(panel_io, &panel_config, &panel));

        esp_lcd_panel_reset(panel);
        // Software reset (RST is NC) needs extra settle time before init commands.
        vTaskDelay(pdMS_TO_TICKS(120));
        esp_lcd_panel_init(panel);
        esp_lcd_panel_invert_color(panel, false);
        const DisplayOrientation orientation = LoadDisplayOrientation();
        ESP_LOGI(TAG, "Display orientation: flip=%d gap=%d,%d", orientation.flip,
                 orientation.gap_x, orientation.gap_y);
        esp_lcd_panel_set_gap(panel, orientation.gap_x, orientation.gap_y);
        // Rotating by 180 degrees inverts both mirror axes.
        esp_lcd_panel_mirror(panel, DISPLAY_MIRROR_X != orientation.flip,
                             DISPLAY_MIRROR_Y != orientation.flip);
        esp_lcd_panel_swap_xy(panel, DISPLAY_SWAP_XY);
        ESP_LOGI(TAG, "LCD panel create success, %p", panel);

        esp_lcd_panel_disp_on_off(panel, true);

        // Clear residual GRAM so a failed assets load does not leave snow on screen.
        std::vector<uint16_t> black(DISPLAY_WIDTH * DISPLAY_HEIGHT, 0);
        esp_lcd_panel_draw_bitmap(panel, 0, 0, DISPLAY_WIDTH, DISPLAY_HEIGHT, black.data());

        ESP_LOGI(TAG, "Create emoji widget, panel: %p, panel_io: %p", panel, panel_io);
        display_ = new anim::EmojiWidget(panel, panel_io);
        // Say which network Peppe was on: with several saved networks it joins
        // the strongest, which may be one without internet.
        display_->SetErrorCallback([](const std::string& message) {
            std::string ssid = WifiManager::GetInstance().GetSsid();
            problem_log::Record("Errore (Wi-Fi " + (ssid.empty() ? std::string("?") : ssid) +
                                "): " + message);
        });

#if CONFIG_ESP_CONSOLE_NONE
        servo_dog_ctrl_config_t config = {
            .fl_gpio_num = FL_GPIO_NUM,
            .fr_gpio_num = FR_GPIO_NUM,
            .bl_gpio_num = BL_GPIO_NUM,
            .br_gpio_num = BR_GPIO_NUM,
        };

        servo_dog_ctrl_init(&config);
#endif
    }

    void InitializeTools()
    {
        auto& mcp_server = McpServer::GetInstance();
        
        // 基础动作控制
        mcp_server.AddTool("self.dog.basic_control", "机器人的基础动作。机器人可以做以下基础动作：\n"
            "forward: 向前移动\nbackward: 向后移动\nturn_left: 向左转\nturn_right: 向右转\nstop: 立即停止当前动作", 
            PropertyList({
                Property("action", kPropertyTypeString),
            }), [this](const PropertyList& properties) -> ReturnValue {
                const std::string& action = properties["action"].value<std::string>();
                if (action == "forward") {
                    servo_dog_ctrl_send(DOG_STATE_FORWARD, NULL);
                } else if (action == "backward") {
                    servo_dog_ctrl_send(DOG_STATE_BACKWARD, NULL);
                } else if (action == "turn_left") {
                    servo_dog_ctrl_send(DOG_STATE_TURN_LEFT, NULL);
                } else if (action == "turn_right") {
                    servo_dog_ctrl_send(DOG_STATE_TURN_RIGHT, NULL);
                } else if (action == "stop") {
                    servo_dog_ctrl_send(DOG_STATE_IDLE, NULL);
                } else {
                    return false;
                }
                return true;
            });
        
        // 扩展动作控制
        mcp_server.AddTool("self.dog.advanced_control", "机器人的扩展动作。机器人可以做以下扩展动作：\n"
            "sway_back_forth: 前后摇摆\nlay_down: 趴下\nsway: 左右摇摆\nretract_legs: 收回腿部\n"
            "shake_hand: 握手\nshake_back_legs: 伸懒腰\njump_forward: 向前跳跃", 
            PropertyList({
                Property("action", kPropertyTypeString),
            }), [this](const PropertyList& properties) -> ReturnValue {
                const std::string& action = properties["action"].value<std::string>();
                if (action == "sway_back_forth") {
                    servo_dog_ctrl_send(DOG_STATE_SWAY_BACK_FORTH, NULL);
                } else if (action == "lay_down") {
                    servo_dog_ctrl_send(DOG_STATE_LAY_DOWN, NULL);
                } else if (action == "sway") {
                    dog_action_args_t args = {
                        .repeat_count = 4,
                    };
                    servo_dog_ctrl_send(DOG_STATE_SWAY, &args);
                } else if (action == "retract_legs") {
                    servo_dog_ctrl_send(DOG_STATE_RETRACT_LEGS, NULL);
                } else if (action == "shake_hand") {
                    servo_dog_ctrl_send(DOG_STATE_SHAKE_HAND, NULL);
                } else if (action == "shake_back_legs") {
                    servo_dog_ctrl_send(DOG_STATE_SHAKE_BACK_LEGS, NULL);
                } else if (action == "jump_forward") {
                    servo_dog_ctrl_send(DOG_STATE_JUMP_FORWARD, NULL);
                } else {
                    return false;
                }
                return true;
            });

        // 灯光控制
        mcp_server.AddTool("self.light.get_power", "获取灯是否打开", PropertyList(), [this](const PropertyList& properties) -> ReturnValue {
            auto color = led_->GetManualColor();
            return color.r != 0 || color.g != 0 || color.b != 0;
        });

        mcp_server.AddTool("self.light.turn_on", "打开灯", PropertyList(), [this](const PropertyList& properties) -> ReturnValue {
            led_->SetManualColor({0xFF, 0xFF, 0xFF});
            return true;
        });

        mcp_server.AddTool("self.light.turn_off", "关闭灯", PropertyList(), [this](const PropertyList& properties) -> ReturnValue {
            led_->SetManualColor({0x00, 0x00, 0x00});
            return true;
        });

        mcp_server.AddTool("self.light.set_rgb", "设置RGB颜色", PropertyList({
            Property("r", kPropertyTypeInteger, 0, 255),
            Property("g", kPropertyTypeInteger, 0, 255),
            Property("b", kPropertyTypeInteger, 0, 255)
        }), [this](const PropertyList& properties) -> ReturnValue {
            int r = properties["r"].value<int>();
            int g = properties["g"].value<int>();
            int b = properties["b"].value<int>();

            led_->SetManualColor({static_cast<uint8_t>(r), static_cast<uint8_t>(g),
                                  static_cast<uint8_t>(b)});
            return true;
        });
    }

public:
    EspHi() : boot_button_(BOOT_BUTTON_GPIO, false, kClockLongPressMs),
        audio_wake_button_(AUDIO_WAKE_BUTTON_GPIO),
        move_wake_button_(MOVE_WAKE_BUTTON_GPIO)
    {
#ifdef CONFIG_ESP_HI_WEB_CONTROL_ENABLED
        esp_log_set_vprintf(LogVprintf);
#endif
        InitializeButtons();
        InitializeIot();
        InitializeSpi();
        InitializeLcdDisplay();
        InitializeTools();
    }

    virtual AudioCodec* GetAudioCodec() override
    {
        static AdcPdmAudioCodec audio_codec(
            AUDIO_INPUT_SAMPLE_RATE,
            AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_ADC_MIC_CHANNEL,
            AUDIO_PDM_SPEAK_P_GPIO,
            AUDIO_PDM_SPEAK_N_GPIO,
            AUDIO_PA_CTL_GPIO);
        return &audio_codec;
    }

    virtual Display* GetDisplay() override
    {
        return display_;
    }

    virtual Led* GetLed() override
    {
        if (state_led_ != nullptr) {
            return state_led_;
        }
        return WifiBoard::GetLed();
    }

    // Peppe: in Wi-Fi configuration mode, show "Peppe v<version>" above the
    // eyes and the hotspot to join below them, next to the spoken prompt.
    // Once connected, start the clock's time synchronisation.
    // The application's own handling of every event is kept unchanged.

    virtual void SetNetworkEventCallback(NetworkEventCallback callback) override
    {
        WifiBoard::SetNetworkEventCallback(
            [this, callback = std::move(callback)](NetworkEvent event, const std::string& data) {
                if (event == NetworkEvent::WifiConfigModeEnter) {
                    in_config_mode_ = true;
                    WatchFirstWifiSetup();
                    // With networks saved, config mode means none of them worked.
                    if (HasSavedWifi()) {
                        std::string why;
                        {
                            std::lock_guard<std::mutex> lock(wifi_problem_mutex_);
                            why = last_wifi_problem_;
                        }
                        problem_log::Record(
                            "Nessuna rete salvata raggiungibile, entrato in configurazione" +
                            (why.empty() ? std::string(" (nessuna rete salvata trovata)")
                                         : "; ultimo errore: " + why));
                    }
                    // Events come from the Wi-Fi tasks; draw from the main task.
                    Application::GetInstance().Schedule([this]() {
                        std::string ssid = WifiManager::GetInstance().GetApSsid();
                        if (display_ != nullptr && !ssid.empty()) {
                            std::string title = "Peppe v";
                            title += esp_app_get_description()->version;
                            display_->ShowWifiConfig(title, ssid);
                        }
                    });
                } else if (event == NetworkEvent::WifiConfigModeExit ||
                           event == NetworkEvent::Connected) {
                    in_config_mode_ = false;
                    if (event == NetworkEvent::Connected) {
                        rome_time::StartSync();
                    }
                    Application::GetInstance().Schedule([this]() {
                        if (display_ != nullptr) {
                            display_->HideWifiConfig();
                        }
                    });
                }
                if (callback) {
                    callback(event, data);
                }
            });
    }
};

DECLARE_BOARD(EspHi);
