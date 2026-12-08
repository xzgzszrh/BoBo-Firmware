// Copyright 2025 Terrence
// SPDX-License-Identifier: Apache-2.0
// 78/uart-eth-modem 0.6.1 with the Metalio E-Ink 4 vendor changes, cut down for BoBoOS
// (lib/Cellular/NOTICE).

// BoBoOS (lib/Cellular): built for the Metalio E-Ink 4 only (its optional 4G module).
#if defined(FREEINK_DEVICE_METALIO_EINK4) && FREEINK_DEVICE_METALIO_EINK4

#include "uart_eth_modem.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

#include <esp_check.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_mac.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <hal/gpio_ll.h>
#include <lwip/dns.h>
#include <lwip/tcpip.h>

// Static member definitions
constexpr uint8_t UartEthModem::kHandshakeRequest[];
constexpr uint8_t UartEthModem::kHandshakeAck[];

UartEthModem::UartEthModem(const Config& config, ReportCallback callback, void* ctx)
    : config_(config), callback_(callback), callback_ctx_(ctx) {
    // Generate MAC address
    esp_read_mac(mac_addr_, ESP_MAC_ETH);
    mac_addr_[5] ^= 0x01;  // Make unique

    // Start() fails without it
    event_group_ = xEventGroupCreate();

    // Initialize driver structure
    driver_.name = "uart_eth";
    driver_.init = [](iot_eth_driver_t* driver) -> esp_err_t {
        // Already initialized
        return ESP_OK;
    };
    driver_.deinit = [](iot_eth_driver_t* driver) -> esp_err_t {
        return ESP_OK;
    };
    driver_.start = [](iot_eth_driver_t* driver) -> esp_err_t {
        return ESP_OK;
    };
    driver_.stop = [](iot_eth_driver_t* driver) -> esp_err_t {
        return ESP_OK;
    };
    driver_.transmit = [](iot_eth_driver_t* driver, uint8_t* buf, size_t len) -> esp_err_t {
        // Get UartEthModem instance using container_of pattern
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        auto* self = reinterpret_cast<UartEthModem*>(reinterpret_cast<char*>(driver) - offsetof(UartEthModem, driver_));
#pragma GCC diagnostic pop
        if (!self->handshake_done_.load()) {
            return ESP_ERR_INVALID_STATE;
        }

        // Non-blocking: enqueue frame for TX task to send
        return self->EnqueueTxFrame(buf, len);
    };
    driver_.get_addr = [](iot_eth_driver_t* driver, uint8_t* mac) -> esp_err_t {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        auto* self = reinterpret_cast<UartEthModem*>(reinterpret_cast<char*>(driver) - offsetof(UartEthModem, driver_));
#pragma GCC diagnostic pop
        memcpy(mac, self->mac_addr_, 6);
        return ESP_OK;
    };
    driver_.set_mediator = [](iot_eth_driver_t* driver, iot_eth_mediator_t* mediator) -> esp_err_t {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Winvalid-offsetof"
        auto* self = reinterpret_cast<UartEthModem*>(reinterpret_cast<char*>(driver) - offsetof(UartEthModem, driver_));
#pragma GCC diagnostic pop
        self->mediator_ = mediator;
        return ESP_OK;
    };
}

UartEthModem::~UartEthModem() {
    Stop();

    // Cleanup resources created in constructor
    if (event_group_) {
        vEventGroupDelete(event_group_);
        event_group_ = nullptr;
    }
}

esp_err_t UartEthModem::Start(Mode mode, uint32_t settle_ms) {
    ESP_LOGI(kTag, "Starting UartEthModem (%s)...", mode == Mode::kProbe ? "probe" : "link");

    if (!event_group_) {
        return ESP_ERR_NO_MEM;
    }
    if (event_queue_) {
        ESP_LOGW(kTag, "Already started");
        return ESP_ERR_INVALID_STATE;
    }

    mode_ = mode;
    settle_ms_ = settle_ms;
    stop_flag_ = false;
    shutting_down_ = false;
    handshake_done_ = false;
    detected_ = false;
    got_ip_ = false;
    cereg_stat_ = 0;
    last_report_ = Report::Signal;
    xEventGroupClearBits(event_group_, kEventStart | kEventHandshakeDone | kEventStop | kEventWake | kEventAtResponse |
                                           kEventSrdyHigh | kEventActiveState | kEventAllTasksDone);

    // Create event queue FIRST (before GPIO init, since ISR uses it)
    event_queue_ = xQueueCreate(32, sizeof(Event));
    // Create TX queue for non-blocking transmit from LWIP
    tx_queue_ = xQueueCreate(kTxQueueDepth, sizeof(TxFrame));
    // Allocate frame reassembly buffer
    reassembly_buffer_ = static_cast<uint8_t*>(heap_caps_malloc(kMaxFrameSize, MALLOC_CAP_INTERNAL));
    reassembly_size_ = 0;
    reassembly_expected_ = 0;
    if (!event_queue_ || !tx_queue_ || !reassembly_buffer_) {
        ESP_LOGE(kTag, "Out of memory");
        CleanupResources();
        return ESP_ERR_NO_MEM;
    }

    esp_err_t ret = InitUart();
    if (ret == ESP_OK) {
        ret = InitGpio();
    }
    if (ret == ESP_OK) {
        // Initialize UART UHCI DMA controller with buffer pool
        UartUhci::Config uhci_cfg = {
            .uart_port = config_.uart_num,
            .dma_burst_size = 32,
            .rx_pool = {
                .buffer_count = config_.rx_buffer_count,
                .buffer_size = config_.rx_buffer_size,
            },
        };
        ret = uart_uhci_.Init(uhci_cfg);
        if (ret != ESP_OK) {
            ESP_LOGE(kTag, "Failed to init UHCI: %s", esp_err_to_name(ret));
        }
    }
    if (ret != ESP_OK) {
        CleanupResources();
        return ret;
    }

    // Register UHCI callbacks
    uart_uhci_.SetRxCallback(UhciRxCallbackStatic, this);

    // Note: Don't start DMA receive here, will be started when entering Active state

    // Create main task (handles all events, no blocking operations)
    const BaseType_t main_ok = xTaskCreate([](void* arg) {
        static_cast<UartEthModem*>(arg)->MainTaskRun();
        vTaskDelete(nullptr);
    }, "uart_eth_main", 4096, this, 10, &main_task_);

    // Create init task
    const BaseType_t init_ok = xTaskCreate([](void* arg) {
        static_cast<UartEthModem*>(arg)->InitTaskRun();
        vTaskDelete(nullptr);
    }, "uart_eth_init", 4096, this, 4, &init_task_);

    // Create TX task (dedicated for non-blocking transmit from LWIP)
    const BaseType_t tx_ok = xTaskCreate([](void* arg) {
        static_cast<UartEthModem*>(arg)->TxTaskRun();
        vTaskDelete(nullptr);
    }, "uart_eth_tx", 3072, this, 9, &tx_task_);  // Priority slightly lower than main

    if (main_ok != pdPASS || init_ok != pdPASS || tx_ok != pdPASS) {
        ESP_LOGE(kTag, "Failed to create tasks");
        // The tasks that started leave on Stop(); the others count as done.
        xEventGroupSetBits(event_group_, (main_ok == pdPASS ? 0 : kEventMainTaskDone) |
                                         (init_ok == pdPASS ? 0 : kEventInitTaskDone) |
                                         (tx_ok == pdPASS ? 0 : kEventTxTaskDone));
        Stop();
        return ESP_ERR_NO_MEM;
    }

    // Signal start (the sequence continues asynchronously in InitTaskRun and is reported
    // through the callback)
    xEventGroupSetBits(event_group_, kEventStart);
    return ESP_OK;
}

esp_err_t UartEthModem::Shutdown() {
    {
        // Held across the flag and the command: the init task sends nothing after this one.
        std::lock_guard<std::mutex> lock(at_mutex_);
        shutting_down_ = true;
        if (detected_.load() && !stop_flag_.load()) {
            std::string resp;
            if (SendAtLocked("AT+CFUN=0", resp, 3000) != ESP_OK) {
                ESP_LOGW(kTag, "AT+CFUN=0 failed");
            }
        }
    }
    return Stop();
}

esp_err_t UartEthModem::Stop() {
    // Check if there's anything to stop: event_queue_ is created in Start()
    // and destroyed in CleanupResources(). If it exists, tasks may be running.
    if (!event_queue_) {
        return ESP_OK;
    }

    ESP_LOGI(kTag, "Stopping UartEthModem...");

    stop_flag_ = true;
    xEventGroupSetBits(event_group_, kEventStop);

    // Send Stop event to main task queue to wake it up from xQueueReceive
    // (MainTask may be blocked on portMAX_DELAY in Idle state)
    Event event = {.type = EventType::Stop, .rx_buffer = nullptr};
    xQueueSend(event_queue_, &event, 0);

    // Send dummy frame to tx_queue to wake up TxTask from xQueueReceive
    // (TxTask may be blocked on portMAX_DELAY waiting for frame)
    TxFrame dummy_frame = {};
    xQueueSend(tx_queue_, &dummy_frame, 0);

    // Wait for tasks to finish (the bits stay set: SendFrame() reads the TX task's)
    auto bits = xEventGroupWaitBits(event_group_, kEventAllTasksDone, pdFALSE, pdTRUE, pdMS_TO_TICKS(10000));
    if ((bits & kEventAllTasksDone) != kEventAllTasksDone) {
        ESP_LOGE(kTag, "Timeout to wait for tasks to finish");
    }

    // Cleanup all resources including iot_eth
    CleanupResources();

    ESP_LOGI(kTag, "UartEthModem stopped");
    return ESP_OK;
}

esp_err_t UartEthModem::SendAt(const std::string& cmd, std::string& response, uint32_t timeout_ms) {
    std::lock_guard<std::mutex> lock(at_mutex_);

    // Check again after acquiring mutex in case Stop() or Shutdown() was called while waiting
    if (stop_flag_.load() || shutting_down_.load()) {
        return ESP_ERR_INVALID_STATE;
    }
    return SendAtLocked(cmd, response, timeout_ms);
}

esp_err_t UartEthModem::SendAtLocked(const std::string& cmd, std::string& response, uint32_t timeout_ms) {
    at_command_response_.clear();
    waiting_for_at_response_ = true;
    xEventGroupClearBits(event_group_, kEventAtResponse);  // Clear any pending

    // Add \r if not present
    std::string cmd_with_cr = cmd;
    if (cmd_with_cr.empty() || cmd_with_cr.back() != '\r') {
        cmd_with_cr += '\r';
    }

    // Send AT command frame
    esp_err_t ret = SendFrame(reinterpret_cast<const uint8_t*>(cmd_with_cr.c_str()), cmd_with_cr.size(), FrameType::kAtCommand);
    if (ret != ESP_OK) {
        waiting_for_at_response_ = false;
        return ret;
    }

    // Wait for response. The stop bit stays set for the other waiters.
    EventBits_t bits = xEventGroupWaitBits(
        event_group_,
        kEventAtResponse | kEventStop,
        pdFALSE,  // Keep the bits
        pdFALSE,  // Wait for any bit
        pdMS_TO_TICKS(timeout_ms)
    );
    xEventGroupClearBits(event_group_, kEventAtResponse);
    waiting_for_at_response_ = false;
    if (!(bits & kEventAtResponse)) {
        if (bits & kEventStop) {
            return ESP_ERR_INVALID_STATE;
        }
        ESP_LOGW(kTag, "AT timeout: %s", cmd.c_str());
        return ESP_ERR_TIMEOUT;
    }

    response = at_command_response_;

    // Check for OK/ERROR
    if (response.find("OK") != std::string::npos) {
        return ESP_OK;
    }
    // ERROR, or neither OK nor ERROR (unexpected)
    return ESP_FAIL;
}

// Private methods

esp_err_t UartEthModem::InitUart() {
    // UHCI DMA mode: only configure UART params, don't install driver (UHCI takes over)
    // Zero-initialize and assign per-field so newly added uart_config_t members
    // across ESP-IDF versions stay defaulted.
    uart_config_t uart_config = {};
    uart_config.baud_rate = config_.baud_rate;
    uart_config.data_bits = UART_DATA_8_BITS;
    uart_config.parity = UART_PARITY_DISABLE;
    uart_config.stop_bits = UART_STOP_BITS_1;
    uart_config.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    uart_config.rx_flow_ctrl_thresh = 0;
    uart_config.source_clk = UART_SCLK_DEFAULT;
    esp_err_t ret = uart_param_config(config_.uart_num, &uart_config);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to configure UART");

    ret = uart_set_pin(config_.uart_num, config_.tx_pin, config_.rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to set UART pins");

    gpio_set_pull_mode(config_.rx_pin, GPIO_PULLUP_ONLY);

    return ESP_OK;
}

esp_err_t UartEthModem::InitGpio() {
    // MRDY pin (output) - Master Ready/Busy
    gpio_config_t io_conf = {};
    io_conf.pin_bit_mask = (1ULL << config_.mrdy_pin);
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;
    esp_err_t ret = gpio_config(&io_conf);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to configure MRDY pin");

    // Set MRDY high initially (idle)
    gpio_set_level(config_.mrdy_pin, 1);
    gpio_sleep_sel_dis(config_.mrdy_pin);

    // SRDY pin (input with interrupt) - Slave Ready/Busy. BoBoOS: pulled up, so a board without
    // the module reads "idle" instead of a floating line.
    io_conf.pin_bit_mask = (1ULL << config_.srdy_pin);
    io_conf.mode = GPIO_MODE_INPUT;
    io_conf.pull_up_en = GPIO_PULLUP_ENABLE;
    io_conf.intr_type = GPIO_INTR_DISABLE;
    ret = gpio_config(&io_conf);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to configure SRDY pin");

    // Enable GPIO wakeup on low level (for light sleep)
    ret = gpio_wakeup_enable(config_.srdy_pin, GPIO_INTR_LOW_LEVEL);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to enable GPIO wakeup");

    srdy_pin_isr_ = config_.srdy_pin;

    // Install ISR handler
    ret = gpio_isr_handler_add(config_.srdy_pin, SrdyIsrHandler, this);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to add ISR handler");

    // Initially configure for wakeup (low level trigger)
    ConfigureSrdyInterrupt(kSrdyInterruptForWakeup);

    return ESP_OK;
}

esp_err_t UartEthModem::InitIotEth() {
    // Install iot_eth driver
    // Local espressif/iot_eth ^0.1 uses user_data (upstream 0.6.1 targets
    // iot_eth ^1.1 with stack_input_info).
    iot_eth_config_t eth_cfg = {
        .driver = &driver_,
        .stack_input = nullptr,
        .user_data = this,
    };

    esp_err_t ret = iot_eth_install(&eth_cfg, &eth_handle_);
    ESP_RETURN_ON_ERROR(ret, kTag, "Failed to install iot_eth driver");

    // Create netif with GARP disabled
    esp_netif_config_t netif_cfg = ESP_NETIF_DEFAULT_ETH();
    // Copy base config to modify flags (original is const)
    esp_netif_inherent_config_t base_cfg = *netif_cfg.base;
    base_cfg.flags = static_cast<esp_netif_flags_t>(base_cfg.flags & ~ESP_NETIF_FLAG_GARP);
    netif_cfg.base = &base_cfg;
    eth_netif_ = esp_netif_new(&netif_cfg);
    if (!eth_netif_) {
        ESP_LOGE(kTag, "Failed to create netif");
        iot_eth_uninstall(eth_handle_);
        eth_handle_ = nullptr;
        return ESP_ERR_NO_MEM;
    }

    // Create glue and attach
    glue_ = iot_eth_new_netif_glue(eth_handle_);
    if (!glue_) {
        ESP_LOGE(kTag, "Failed to create netif glue");
        esp_netif_destroy(eth_netif_);
        eth_netif_ = nullptr;
        iot_eth_uninstall(eth_handle_);
        eth_handle_ = nullptr;
        return ESP_ERR_NO_MEM;
    }

    esp_netif_attach(eth_netif_, glue_);

    // Start iot_eth
    ret = iot_eth_start(eth_handle_);
    if (ret != ESP_OK) {
        ESP_LOGE(kTag, "Failed to start iot_eth");
        iot_eth_del_netif_glue(glue_);
        glue_ = nullptr;
        esp_netif_destroy(eth_netif_);
        eth_netif_ = nullptr;
        iot_eth_uninstall(eth_handle_);
        eth_handle_ = nullptr;
        return ret;
    }

    // Register IP event handler to detect when we get an IP address
    ret = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_ETH_GOT_IP,
                                              &IpEventHandler, this,
                                              &ip_event_handler_instance_);
    if (ret != ESP_OK) {
        ESP_LOGE(kTag, "Failed to register IP event handler");
        iot_eth_stop(eth_handle_);
        iot_eth_del_netif_glue(glue_);
        glue_ = nullptr;
        esp_netif_destroy(eth_netif_);
        eth_netif_ = nullptr;
        iot_eth_uninstall(eth_handle_);
        eth_handle_ = nullptr;
        return ret;
    }

    // Notify iot_eth of link state changes (critical for netif to work)
    // This triggers IOT_ETH_EVENT_CONNECTED which starts DHCP
    if (mediator_) {
        // iot_eth 0.x needs GET_MAC to populate MAC; LL_INIT alone is a no-op.
        mediator_->on_stage_changed(mediator_, IOT_ETH_STAGE_GET_MAC, nullptr);
        iot_eth_link_t link_status = IOT_ETH_LINK_UP;
        mediator_->on_stage_changed(mediator_, IOT_ETH_STAGE_LINK, &link_status);
    }

    // Clear DNS cache
    tcpip_callback([](void* arg) -> void {
        dns_clear_cache();
    }, nullptr);

    return ESP_OK;
}

void UartEthModem::DeinitUart() {
    // UHCI mode: UART driver is not installed, just disconnect pins and reset GPIO
    // Disconnect UART pins (set to UART_PIN_NO_CHANGE disconnects the signal)
    uart_set_pin(config_.uart_num, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE,
                 UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    // Reset GPIO pins to default state (input, no pull) to save power
    gpio_reset_pin(config_.tx_pin);
    gpio_reset_pin(config_.rx_pin);
}

void UartEthModem::DeinitGpio() {
    srdy_pin_isr_ = GPIO_NUM_NC;
    gpio_wakeup_disable(config_.srdy_pin);
    gpio_isr_handler_remove(config_.srdy_pin);
    // Re-enable sleep select (was disabled in InitGpio for MRDY)
    gpio_sleep_sel_en(config_.mrdy_pin);
    // Reset GPIO pins to default state (input, no pull) to save power
    gpio_reset_pin(config_.mrdy_pin);
    gpio_reset_pin(config_.srdy_pin);
}

void UartEthModem::DeinitIotEth() {
    // Unregister IP event handler first
    if (ip_event_handler_instance_) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_ETH_GOT_IP,
                                              ip_event_handler_instance_);
        ip_event_handler_instance_ = nullptr;
    }
    if (eth_handle_) {
        iot_eth_stop(eth_handle_);
    }
    if (glue_) {
        iot_eth_del_netif_glue(glue_);
        glue_ = nullptr;
    }
    if (eth_netif_) {
        // Stop DHCP client first to prevent use-after-free in dhcp_fine_tmr
        // The DHCP timer runs periodically and accesses netif's DHCP data;
        // destroying netif without stopping DHCP causes crash.
        esp_netif_dhcpc_stop(eth_netif_);
        esp_netif_destroy(eth_netif_);
        eth_netif_ = nullptr;
    }
    if (eth_handle_) {
        iot_eth_uninstall(eth_handle_);
        eth_handle_ = nullptr;
    }
    mediator_ = nullptr;
}

// TX task: unified task for all frame transmission
// All frames (AT commands, handshake, Ethernet) go through this single path,
// eliminating resource contention between SendFrame and direct UHCI access.
void UartEthModem::TxTaskRun() {
    while (!stop_flag_.load()) {
        TxFrame frame;
        // Wait for frame in queue (blocks here, not in LWIP context)
        if (xQueueReceive(tx_queue_, &frame, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (stop_flag_.load()) {
            // Cleanup frame if stopping (the frames still queued fail below)
            free(frame.data);
            if (frame.done_sem) {
                if (frame.result) {
                    *frame.result = ESP_ERR_INVALID_STATE;
                }
                xSemaphoreGive(frame.done_sem);
            }
            break;
        }

        esp_err_t ret = ESP_OK;

        // Enter active state if needed (via MainTask)
        if (working_state_.load() != WorkingState::Active) {
            Event event = {.type = EventType::TxRequest, .rx_buffer = nullptr};
            xQueueSend(event_queue_, &event, pdMS_TO_TICKS(10));

            // Wait for active state
            EventBits_t bits = xEventGroupWaitBits(
                event_group_,
                kEventActiveState | kEventStop,
                pdFALSE,
                pdFALSE,
                pdMS_TO_TICKS(200) // Increased from 50ms for slow wakeup
            );

            if (!(bits & kEventActiveState)) {
                if (bits & kEventStop) {
                    ret = ESP_ERR_INVALID_STATE;
                } else {
                    ESP_LOGE(kTag, "TX task: timeout waiting for active state");
                    ret = ESP_ERR_TIMEOUT;
                }
            }
        }

        if (ret == ESP_OK) {
            // Update activity time
            last_activity_time_us_ = esp_timer_get_time();

            // Clear event bits before sending
            gpio_set_intr_type(config_.srdy_pin, GPIO_INTR_NEGEDGE);
            gpio_intr_enable(config_.srdy_pin);
            xEventGroupClearBits(event_group_, kEventSrdyHigh);

            // Transmit via UHCI (Synchronous FIFO mode)
            ret = uart_uhci_.Transmit(frame.data, frame.length);
            if (ret != ESP_OK) {
                ESP_LOGE(kTag, "TX task: UHCI transmit failed: %s", esp_err_to_name(ret));
            }
        }

        if (ret == ESP_OK) {
            // Wait for ACK (SRDY high). The stop bit stays set for the other waiters.
            EventBits_t bits = xEventGroupWaitBits(
                event_group_,
                kEventSrdyHigh | kEventStop,
                pdFALSE,
                pdFALSE,  // wait for any bit
                pdMS_TO_TICKS(kAckTimeoutMs)
            );
            xEventGroupClearBits(event_group_, kEventSrdyHigh);

            if (!(bits & kEventSrdyHigh)) {
                if (bits & kEventStop) {
                    ret = ESP_ERR_INVALID_STATE;
                } else {
                    // ACK timeout - assume data was received
                    ESP_LOGW(kTag, "TX task: ACK timeout in %ld us", (long)(esp_timer_get_time() - last_activity_time_us_));
                }
            }
        }

        ConfigureSrdyInterrupt(kSrdyInterruptForAck);
        // Cleanup and notify
        free(frame.data);
        if (frame.done_sem) {
            if (frame.result) {
                *frame.result = ret;
            }
            xSemaphoreGive(frame.done_sem);
        }
    }

    // Frames left in the queue: their senders get INVALID_STATE (SendFrame() waits for every
    // frame it queued while this task runs).
    TxFrame frame;
    while (xQueueReceive(tx_queue_, &frame, 0) == pdTRUE) {
        free(frame.data);
        if (frame.done_sem) {
            if (frame.result) {
                *frame.result = ESP_ERR_INVALID_STATE;
            }
            xSemaphoreGive(frame.done_sem);
        }
    }

    xEventGroupSetBits(event_group_, kEventTxTaskDone);
}

// Main task: handles all events (using UHCI DMA, no blocking I/O)
void UartEthModem::MainTaskRun() {
    // Initialize MRDY to high (not busy, allow slave to sleep)
    SetMrdy(MrdyLevel::High);
    working_state_.store(WorkingState::Idle);

    while (!stop_flag_.load()) {
        // Calculate next timeout based on current state
        TickType_t wait_ticks = CalculateNextTimeout();

        Event event;
        if (xQueueReceive(event_queue_, &event, wait_ticks) == pdTRUE) {
            HandleEvent(event);
        } else {
            // Timeout occurred
            HandleIdleTimeout();
        }
    }

    // Ensure we're in idle state before exiting
    if (working_state_.load() != WorkingState::Idle) {
        EnterIdleState();
    }

    xEventGroupSetBits(event_group_, kEventMainTaskDone);
}

// UHCI RX callback static wrapper (called from ISR context)
bool IRAM_ATTR UartEthModem::UhciRxCallbackStatic(const UartUhci::RxEventData& data, void* user_data) {
    auto* self = static_cast<UartEthModem*>(user_data);
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;

    // Send RxData event to main task with buffer pointer
    Event event = {
        .type = EventType::RxData,
        .rx_buffer = data.buffer,
    };

    xQueueSendFromISR(self->event_queue_, &event, &xHigherPriorityTaskWoken);

    return xHigherPriorityTaskWoken == pdTRUE;
}

// Calculate next timeout based on current working state
TickType_t UartEthModem::CalculateNextTimeout() {
    WorkingState state = working_state_.load();

    if (state == WorkingState::Idle) {
        // In idle state, wait indefinitely for events
        return portMAX_DELAY;
    }

    if (state == WorkingState::PendingActive) {
        // In pending active state, wait for SRDY low with timeout
        return pdMS_TO_TICKS(100);  // Increased from 50ms for slow slave wakeup
    }

    if (state == WorkingState::Active) {
        // In active state, calculate remaining time until idle timeout
        int64_t now_us = esp_timer_get_time();
        int64_t elapsed_us = now_us - last_activity_time_us_;
        int64_t elapsed_ms = elapsed_us / 1000;
        int64_t remaining_ms = kIdleTimeoutMs - elapsed_ms;

        if (remaining_ms <= 0) {
            return 0;  // Already timed out
        }
        return pdMS_TO_TICKS(remaining_ms);
    }

    if (state == WorkingState::PendingIdle) {
        // In pending idle state, check SRDY periodically
        return pdMS_TO_TICKS(10);  // Check every 10ms
    }

    return portMAX_DELAY;
}

// Handle incoming event
void UartEthModem::HandleEvent(const Event& event) {
    switch (event.type) {
        case EventType::TxRequest: {
            // Master wants to send data
            WorkingState state = working_state_.load();
            if (state == WorkingState::Idle || state == WorkingState::PendingIdle) {
                // Need to wake up slave first (or ensure slave stays awake)
                // Always go through PendingActive to avoid race condition:
                // In PendingIdle, MRDY is high. Even if SRDY is low now,
                // slave could see MRDY high and start sleeping before we
                // call EnterActiveState(). So always set MRDY low first,
                // then wait for SRDY low confirmation.
                EnterPendingActiveState();
            }
            // If already Active or PendingActive, nothing to do
            break;
        }

        case EventType::SrdyLow:
            HandleSrdyLow();
            break;

        case EventType::SrdyHigh:
            HandleSrdyHigh();
            break;

        case EventType::RxData:
            HandleRxData(event.rx_buffer);
            break;

        case EventType::Stop:
            stop_flag_.store(true);
            break;

        default:
            break;
    }
}

// Handle data received via DMA buffer pool
void UartEthModem::HandleRxData(UartUhci::RxBuffer* buffer) {
    if (!buffer || buffer->size == 0) {
        if (buffer) {
            uart_uhci_.ReturnBuffer(buffer);
        }
        return;
    }

    // Ensure we're in active state
    if (working_state_.load() != WorkingState::Active) {
        EnterActiveState();
    }

    // Update activity time
    last_activity_time_us_ = esp_timer_get_time();

    uint8_t* data = buffer->data;
    size_t size = buffer->size;
    size_t offset = 0;

    // Process data, potentially multiple frames or partial frames
    while (offset < size) {
        if (reassembly_size_ == 0) {
            // Not currently reassembling, look for new frame header
            size_t remaining = size - offset;

            if (remaining < sizeof(FrameHeader)) {
                // Not enough data for header, copy to reassembly buffer
                memcpy(reassembly_buffer_, data + offset, remaining);
                reassembly_size_ = remaining;
                reassembly_expected_ = 0;  // Don't know expected size yet
                break;
            }

            // Parse header
            FrameHeader* header = reinterpret_cast<FrameHeader*>(data + offset);
            if (!header->ValidateChecksum()) {
                // Invalid header - likely end of valid data or corruption
                // Don't scan further, just discard remaining data
                break;
            }

            uint16_t payload_len = header->GetPayloadLength();
            size_t frame_size = sizeof(FrameHeader) + payload_len;

            if (frame_size > kMaxFrameSize) {
                ESP_LOGW(kTag, "Frame too large: %u bytes", static_cast<unsigned>(frame_size));
                offset++;
                continue;
            }

            if (remaining >= frame_size) {
                // Complete frame available, process directly
                ProcessReceivedFrame(data + offset, frame_size);
                offset += frame_size;

                // Send ACK after processing complete frame
                SendAckPulse();
            } else {
                // Partial frame, copy to reassembly buffer
                memcpy(reassembly_buffer_, data + offset, remaining);
                reassembly_size_ = remaining;
                reassembly_expected_ = frame_size;
                break;
            }
        } else {
            // Currently reassembling a frame
            size_t remaining = size - offset;

            if (reassembly_expected_ == 0) {
                // Still need to determine frame size (was missing header bytes)
                size_t need_for_header = sizeof(FrameHeader) - reassembly_size_;
                size_t copy_size = std::min(remaining, need_for_header);
                memcpy(reassembly_buffer_ + reassembly_size_, data + offset, copy_size);
                reassembly_size_ += copy_size;
                offset += copy_size;

                if (reassembly_size_ >= sizeof(FrameHeader)) {
                    // Now we have the header
                    FrameHeader* header = reinterpret_cast<FrameHeader*>(reassembly_buffer_);
                    if (!header->ValidateChecksum()) {
                        reassembly_size_ = 0;
                        reassembly_expected_ = 0;
                        break;  // Stop processing this buffer
                    }
                    uint16_t payload_len = header->GetPayloadLength();
                    reassembly_expected_ = sizeof(FrameHeader) + payload_len;

                    if (reassembly_expected_ > kMaxFrameSize) {
                        ESP_LOGW(kTag, "Reassembled frame too large: %u bytes", static_cast<unsigned>(reassembly_expected_));
                        reassembly_size_ = 0;
                        reassembly_expected_ = 0;
                        continue;
                    }
                }
                continue;
            }

            // We know the expected size, continue collecting data
            size_t need = reassembly_expected_ - reassembly_size_;
            size_t copy_size = std::min(remaining, need);

            if (reassembly_size_ + copy_size > kMaxFrameSize) {
                ESP_LOGW(kTag, "Reassembly buffer overflow");
                reassembly_size_ = 0;
                reassembly_expected_ = 0;
                break;
            }

            memcpy(reassembly_buffer_ + reassembly_size_, data + offset, copy_size);
            reassembly_size_ += copy_size;
            offset += copy_size;

            if (reassembly_size_ >= reassembly_expected_) {
                // Frame complete, process it
                ProcessReceivedFrame(reassembly_buffer_, reassembly_expected_);
                reassembly_size_ = 0;
                reassembly_expected_ = 0;

                // Send ACK after processing complete frame
                SendAckPulse();
            }
        }
    }

    // Return buffer to pool
    uart_uhci_.ReturnBuffer(buffer);
}

// Handle SRDY low event: Slave wants to send data or is ready to receive
void UartEthModem::HandleSrdyLow() {
    WorkingState state = working_state_.load();

    if (state == WorkingState::PendingActive) {
        // Slave acknowledged our wakeup, now enter active state
        EnterActiveState();
    } else if (state == WorkingState::Idle || state == WorkingState::PendingIdle) {
        // Slave is waking us up (slave-initiated), enter active state directly
        EnterActiveState();
    }
}

// Handle SRDY high event: Slave ACK or entering sleep
void UartEthModem::HandleSrdyHigh() {
    WorkingState state = working_state_.load();

    if (state == WorkingState::PendingIdle) {
        // Both sides are now idle, enter idle state
        EnterIdleState();  // This will configure interrupt for wakeup
    }
}

// Handle idle timeout
void UartEthModem::HandleIdleTimeout() {
    WorkingState state = working_state_.load();

    if (state == WorkingState::PendingActive) {
        // Timeout waiting for slave to wake up
        // Check if SRDY is already low (we might have missed the interrupt)
        if (!IsSrdyLow()) {
            // Slave not responding, signal timeout but enter active state anyway
            // (the TX will likely fail, but that's handled at higher level)
            ESP_LOGW(kTag, "Slave not responding (SRDY still high), forcing active state");
        }
        EnterActiveState();
    } else if (state == WorkingState::Active) {
        // Timeout in active state, enter pending idle
        EnterPendingIdleState();
    } else if (state == WorkingState::PendingIdle) {
        // Check if SRDY is high
        if (!IsSrdyLow()) {
            EnterIdleState();
        }
        // If SRDY is still low, slave has data to send
        // Stay in pending idle and wait for SRDY high event
    }
}

// Enter pending active state: Master initiates wakeup, wait for slave
void UartEthModem::EnterPendingActiveState() {
    WorkingState prev_state = working_state_.load();
    if (prev_state != WorkingState::Idle && prev_state != WorkingState::PendingIdle) {
        return;  // Only valid from Idle or PendingIdle state
    }

    // Set MRDY low first to prevent slave from sleeping
    SetMrdy(MrdyLevel::Low);

    // Check if SRDY is already low (slave still active or already responded)
    // This avoids waiting for an interrupt that will never come
    if (IsSrdyLow()) {
        // Slave is already ready, go directly to active state
        EnterActiveState();
        return;
    }

    // Update state
    working_state_.store(WorkingState::PendingActive);

    // Configure SRDY interrupt to detect slave wakeup (falling edge -> low)
    ConfigureSrdyInterrupt(kSrdyInterruptForAck);
}

// Enter active working state
void UartEthModem::EnterActiveState() {
    WorkingState prev_state = working_state_.load();
    if (prev_state == WorkingState::Active) {
        // Already active, just signal in case someone is waiting
        xEventGroupSetBits(event_group_, kEventActiveState);
        return;
    }

    // Start DMA receive if not already running
    // (DMA keeps running during PendingIdle, so check before starting)
    if (!uart_uhci_.IsReceiving()) {
        esp_err_t ret = uart_uhci_.StartReceive();
        if (ret != ESP_OK) {
            ESP_LOGE(kTag, "Failed to start UHCI receive: %s", esp_err_to_name(ret));
        }
    }

    // Set MRDY low (busy) - may already be low from PendingActive
    SetMrdy(MrdyLevel::Low);

    // Update state
    working_state_.store(WorkingState::Active);
    last_activity_time_us_ = esp_timer_get_time();

    // Signal that active state is ready (DMA receive started)
    xEventGroupSetBits(event_group_, kEventActiveState);
}

// Enter pending idle state
void UartEthModem::EnterPendingIdleState() {
    if (working_state_.load() != WorkingState::Active) {
        return;  // Not in active state
    }

    // Set MRDY high (not busy, allow slave to sleep)
    SetMrdy(MrdyLevel::High);

    // Update state
    working_state_.store(WorkingState::PendingIdle);
}

// Enter idle/sleep state
void UartEthModem::EnterIdleState() {
    // Clear active state bit (DMA will be stopped)
    xEventGroupClearBits(event_group_, kEventActiveState);

    // Ensure MRDY is high
    SetMrdy(MrdyLevel::High);

    // Update state
    working_state_.store(WorkingState::Idle);

    // Stop DMA receive to release UHCI's NO_LIGHT_SLEEP lock
    uart_uhci_.StopReceive();

    // Configure SRDY interrupt for wakeup (low level trigger)
    ConfigureSrdyInterrupt(kSrdyInterruptForWakeup);
}

void UartEthModem::InitTaskRun() {
    // Wait for start signal (or a Stop() that came first)
    xEventGroupWaitBits(event_group_, kEventStart | kEventStop, pdFALSE, pdFALSE, portMAX_DELAY);

    if (Sleep(settle_ms_)) {
        if (mode_ == Mode::kProbe) {
            const bool found = AtDetect() == ESP_OK;
            if (!stop_flag_.load()) {
                Notify(found ? Report::Detected : Report::NotDetected);
            }
        } else {
            RunLink();
        }
    }

    xEventGroupSetBits(event_group_, kEventInitTaskDone);
}

bool UartEthModem::Sleep(uint32_t ms) {
    if (ms && !stop_flag_.load()) {
        xEventGroupWaitBits(event_group_, kEventStop | kEventWake, pdFALSE, pdFALSE, pdMS_TO_TICKS(ms));
    }
    return !stop_flag_.load();
}

void UartEthModem::Notify(Report report, int value) {
    if (report != Report::Signal && report != Report::SimSlot) {
        if (report == last_report_) {
            return;
        }
        last_report_ = report;
        ESP_LOGI(kTag, "State %d", static_cast<int>(report));
    }
    if (callback_) {
        callback_(report, value, callback_ctx_);
    }
}

void UartEthModem::Fail(Report report) {
    if (detected_.load()) {
        // Radio off: the module stays powered (shared rail) until Stop()
        std::string resp;
        SendAt("AT+CFUN=0", resp, 3000);
    }
    Notify(report);
    // The main and TX tasks leave on Stop(); nothing else is sent meanwhile
    stop_flag_ = true;
    xEventGroupSetBits(event_group_, kEventStop);
}

// Link mode: the vendor's normal init sequence and the SIM slot, then the checks every second for a minute and
// every 30 s after that (AT+CPIN? until READY, AT+CEREG?, AT+CSQ). The data link comes up the
// first time the module is registered; a later loss of registration only changes the report.
void UartEthModem::RunLink() {
    std::string resp;

    // Step 1: AT test. The link only starts for a module the probe found, so silence here is the
    // module still busy: typically finishing the previous session's AT+CFUN=0, which can take
    // several seconds while it is registering (a SIM slot change restarts the link right then).
    // Ask again for a while before reporting no module.
    constexpr int kDetectRounds = 3;
    constexpr uint32_t kDetectPauseMs = 1000;
    ESP_LOGI(kTag, "Detecting modem...");
    esp_err_t detect = AtDetect();
    for (int round = 1; detect != ESP_OK && round < kDetectRounds && Sleep(kDetectPauseMs); ++round) {
        ESP_LOGW(kTag, "Modem silent, detecting again (%d/%d)", round + 1, kDetectRounds);
        detect = AtDetect();
    }
    if (detect != ESP_OK) {
        if (!stop_flag_.load()) {
            ESP_LOGE(kTag, "Modem not detected");
            Fail(Report::NotDetected);
        }
        return;
    }
    Notify(Report::Detected);

    if (ConfigureNetwork() != ESP_OK || !SelectSimSlot()) {
        if (!stop_flag_.load()) {
            ESP_LOGE(kTag, "Modem setup failed");
            Fail(Report::Failed);
        }
        return;
    }

    // Enable CEREG URC
    SendAt("AT+CEREG=2", resp);

    const TickType_t began = xTaskGetTickCount();
    bool sim = false;
    bool link = false;
    int signal = -1;
    while (!stop_flag_.load()) {
        // A registration URC or the address during the checks below ends the next wait early
        xEventGroupClearBits(event_group_, kEventWake);
        const uint32_t elapsed = pdTICKS_TO_MS(xTaskGetTickCount() - began);

        if (!sim) {
            sim = SendAt("AT+CPIN?", resp, 1000) == ESP_OK && resp.find("+CPIN: READY") != std::string::npos;
            // CME ERROR 10: no SIM inserted
            if (!sim && (resp.find("+CME ERROR: 10") != std::string::npos || elapsed >= kSimWaitMs)) {
                Notify(Report::NoSim);
            }
        }
        if (sim) {
            if (SendAt("AT+CEREG?", resp, 1000) == ESP_OK) {
                ParseAtResponse(resp);
            }
            const int stat = cereg_stat_.load();
            const bool registered = stat == 1 || stat == 5;
            if (registered && !link) {
                if (StartDataLink() != ESP_OK) {
                    if (!stop_flag_.load()) {
                        ESP_LOGE(kTag, "Data link failed");
                        Fail(Report::Failed);
                    }
                    return;
                }
                link = true;
            }

            if (SendAt("AT+CSQ", resp, 500) == ESP_OK) {
                // Parse +CSQ: rssi,ber
                const auto pos = resp.find("+CSQ:");
                int rssi = 99;
                if (pos != std::string::npos && sscanf(resp.c_str() + pos, "+CSQ: %d", &rssi) == 1 && rssi != signal) {
                    signal = rssi;
                    Notify(Report::Signal, rssi);
                }
            }

            if (registered) {
                Notify(got_ip_.load() ? Report::Online : Report::Registering);
            } else {
                // 3: registration denied
                Notify(stat == 3 || elapsed >= kSettlingMs ? Report::NoService : Report::Registering);
            }
        }

        Sleep(!link && elapsed < kSettlingMs ? kFastPollMs : kSlowPollMs);
    }
}

// The SIM slot, then the radio on (AT+CFUN=1); false when the radio stays off. The module keeps
// its slot (AT+ECSIMCFG=SimSlot) and changes it at CFUN=0, as the vendor's 设置 › 网络 does.
// kSimAuto starts with the tray and moves to the built-in card when the tray holds no card. The
// slot in use goes to the callback (Report::SimSlot).
bool UartEthModem::SelectSimSlot() {
    std::string resp;
    const int want = config_.sim_slot;
    int slot = QuerySimSlot();
    const int first = want == kSimAuto ? kSimTray : want;
    if (first >= 0 && slot != first && SwitchSimSlot(first)) {
        slot = first;
    }
    if (stop_flag_.load() || SendAt("AT+CFUN=1", resp, 10000) != ESP_OK) {
        return false;
    }
    if (want == kSimAuto && slot == kSimTray && ProbeSim(4000) == 0) {
        ESP_LOGI(kTag, "No card in the tray: the built-in card");
        if (SwitchSimSlot(kSimBuiltIn)) {
            slot = kSimBuiltIn;
        }
        if (stop_flag_.load() || SendAt("AT+CFUN=1", resp, 10000) != ESP_OK) {
            return false;
        }
    }
    if (slot >= 0) {
        Notify(Report::SimSlot, slot);
    }
    return true;
}

// AT+ECSIMCFG? lists "SimSlot",<n> among the SIM settings; -1 when it does not say.
int UartEthModem::QuerySimSlot() {
    std::string resp;
    int slot = -1;
    if (SendAt("AT+ECSIMCFG?", resp, 1000) == ESP_OK) {
        const auto pos = resp.find("\"SimSlot\",");
        if (pos == std::string::npos || sscanf(resp.c_str() + pos, "\"SimSlot\",%d", &slot) != 1) {
            slot = -1;
        }
    }
    return slot;
}

// The vendor's switch (settings_network_sim.cc): radio off, a pause, the slot, a pause. The radio
// stays off.
bool UartEthModem::SwitchSimSlot(int slot) {
    std::string resp;
    SendAt("AT+CFUN=0", resp, 8000);
    if (!Pause(500)) {
        return false;
    }
    const bool ok = SendAt("AT+ECSIMCFG=SimSlot," + std::to_string(slot), resp, 5000) == ESP_OK;
    ESP_LOGI(kTag, "SIM slot -> %d: %s", slot, ok ? "ok" : "failed");
    return Pause(500) && ok;
}

// The card in the slot in use, the radio on: 1 it answers (CPIN READY); 0 no card (CME ERROR 10
// three times running, 1.5 s, which a card still starting up outlasts); -1 neither in wait_ms.
int UartEthModem::ProbeSim(uint32_t wait_ms) {
    std::string resp;
    int absent = 0;
    for (uint32_t waited = 0; !stop_flag_.load(); waited += 500) {
        if (SendAt("AT+CPIN?", resp, 1000) == ESP_OK && resp.find("+CPIN: READY") != std::string::npos) {
            return 1;
        }
        absent = resp.find("+CME ERROR: 10") != std::string::npos ? absent + 1 : 0;
        if (absent >= 3) {
            return 0;
        }
        if (waited >= wait_ms || !Pause(500)) {
            break;
        }
    }
    return -1;
}

// A fixed wait that a registration URC does not cut short; false once Stop() was asked for.
bool UartEthModem::Pause(uint32_t ms) {
    xEventGroupClearBits(event_group_, kEventWake);
    return Sleep(ms);
}

// The vendor's network setup: NAT once, the configured UART rate, a module reset when either changed.
esp_err_t UartEthModem::ConfigureNetwork() {
    std::string resp;
    bool modem_need_reset = false;
    const bool baud_changed = (detect_baud_rate_ != config_.baud_rate);

    // Check and configure network settings
    ESP_LOGI(kTag, "Checking network configuration...");
    esp_err_t ret = SendAt("AT+ECNETCFG?", resp, 1000);
    if (ret != ESP_OK || resp.find("+ECNETCFG: \"nat\",1") == std::string::npos) {
        // First-time configuration
        ESP_LOGI(kTag, "Configuring network (first-time setup)...");
        SendAtWithRetry("AT+ECPCFG=\"usbCtrl\",1", resp, 1000, 3);
        SendAtWithRetry("AT+ECNETCFG=\"nat\",1,\"192.168.10.2\"", resp, 1000, 3);
        modem_need_reset = true;
    }

    if (baud_changed) {
        ESP_LOGI(kTag, "Setting baud rate to configured value: %d", config_.baud_rate);
        SendAt("AT+XJCFG=netPortBaudRate," + std::to_string(config_.baud_rate), resp);
        modem_need_reset = true;
    }

    if (!modem_need_reset) {
        return ESP_OK;
    }

    // Reset after configuration
    SendAt("AT+ECRST", resp, 500);
    if (baud_changed) {
        uart_set_baudrate(config_.uart_num, config_.baud_rate);
    }
    if (!Sleep(1500)) {
        return ESP_ERR_INVALID_STATE;
    }
    // Wait for modem to respond
    ret = SendAtWithRetry("AT", resp, 500, 20);
    if (ret != ESP_OK) {
        ESP_LOGE(kTag, "Modem not responding after reset");
    }
    return ret;
}

// The vendor's data link start: the network device, the handshake, modem sleep, then the netif.
esp_err_t UartEthModem::StartDataLink() {
    std::string resp;
    int state = 0;
    if (SendAt("AT+ECNETDEVCTL?", resp, 1000) == ESP_OK) {
        sscanf(resp.c_str(), "\r\n+ECNETDEVCTL: %*d,%*d,%*d,%d", &state);
    }
    if (state == 1) {
        ESP_LOGI(kTag, "Network device already started");
        handshake_done_ = true;
        xEventGroupSetBits(event_group_, kEventHandshakeDone);
    } else {
        ESP_LOGI(kTag, "Starting network device...");
        ESP_RETURN_ON_ERROR(SendAt("AT+ECNETDEVCTL=2,1,1", resp, 5000), kTag, "Failed to start network device");
        // Send handshake request
        ESP_RETURN_ON_ERROR(SendFrame(kHandshakeRequest, sizeof(kHandshakeRequest), FrameType::kEthernet), kTag,
                            "Handshake request send failed");
    }

    // Wait for handshake ACK
    auto bits = xEventGroupWaitBits(event_group_, kEventHandshakeDone | kEventStop, pdFALSE, pdFALSE,
                                    pdMS_TO_TICKS(kHandshakeTimeoutMs));
    if (!(bits & kEventHandshakeDone)) {
        if (bits & kEventStop) {
            return ESP_ERR_INVALID_STATE;
        }
        ESP_LOGE(kTag, "Handshake timeout");
        return ESP_ERR_TIMEOUT;
    }
    ESP_LOGI(kTag, "Handshake successful");

    // Set modem sleep parameters
    ESP_RETURN_ON_ERROR(SendAt("AT+ECSCLKEX=1," + std::to_string(kModemSleepTimeoutS) + ",30", resp, 1000), kTag,
                        "Failed to set modem sleep parameters");

    return InitIotEth();
}

// Enqueue TX frame for non-blocking transmission
esp_err_t UartEthModem::EnqueueTxFrame(const uint8_t* buf, size_t len) {
    // Allocate frame with header (DMA compatible memory)
    size_t total_len = sizeof(FrameHeader) + len;
    uint8_t* buffer = static_cast<uint8_t*>(heap_caps_malloc(total_len, MALLOC_CAP_DMA));
    if (!buffer) {
        ESP_LOGE(kTag, "Failed to allocate TX buffer for queue");
        return ESP_ERR_NO_MEM;
    }

    // Build header
    FrameHeader* header = reinterpret_cast<FrameHeader*>(buffer);
    memset(header->raw, 0, sizeof(header->raw));
    header->SetPayloadLength(len);
    header->SetSequence(seq_no_++);
    header->SetFlowControl(false);  // XON = 0 (permit to send)
    header->SetType(FrameType::kEthernet);
    header->UpdateChecksum();

    // Copy payload
    memcpy(buffer + sizeof(FrameHeader), buf, len);

    // Enqueue frame (non-blocking, no completion notification)
    TxFrame frame = {
        .data = buffer,
        .length = total_len,
        .done_sem = nullptr,
        .result = nullptr
    };
    if (xQueueSend(tx_queue_, &frame, 0) != pdTRUE) {
        ESP_LOGW(kTag, "TX queue full, dropping frame");
        free(buffer);
        return ESP_ERR_NO_MEM;  // Queue full
    }

    return ESP_OK;
}

// Send frame (public interface): enqueue and wait for completion
// All transmission goes through TxTaskRun to avoid resource contention.
esp_err_t UartEthModem::SendFrame(const uint8_t* data, size_t length, FrameType type) {
    // Allocate frame with header (DMA compatible memory)
    size_t total_len = sizeof(FrameHeader) + length;
    uint8_t* buffer = static_cast<uint8_t*>(heap_caps_malloc(total_len, MALLOC_CAP_DMA));
    if (!buffer) {
        ESP_LOGE(kTag, "Failed to allocate TX buffer");
        return ESP_ERR_NO_MEM;
    }

    // Build header
    FrameHeader* header = reinterpret_cast<FrameHeader*>(buffer);
    memset(header->raw, 0, sizeof(header->raw));
    header->SetPayloadLength(length);
    header->SetSequence(seq_no_++);
    header->SetFlowControl(false);  // XON = 0 (permit to send), XOFF = 1 (shall not send)
    header->SetType(type);
    header->UpdateChecksum();

    // Copy payload
    memcpy(buffer + sizeof(FrameHeader), data, length);

    // Create binary semaphore for synchronous wait
    SemaphoreHandle_t done_sem = xSemaphoreCreateBinary();
    if (!done_sem) {
        ESP_LOGE(kTag, "Failed to create semaphore");
        free(buffer);
        return ESP_ERR_NO_MEM;
    }

    // Prepare frame with completion notification
    esp_err_t result = ESP_OK;
    TxFrame frame = {
        .data = buffer,
        .length = total_len,
        .done_sem = done_sem,
        .result = &result
    };

    // Enqueue frame (block for a short time if queue is full)
    if (xQueueSend(tx_queue_, &frame, pdMS_TO_TICKS(100)) != pdTRUE) {
        ESP_LOGW(kTag, "TX queue full, cannot send frame");
        vSemaphoreDelete(done_sem);
        free(buffer);
        return ESP_ERR_NO_MEM;
    }

    // Wait for the TX task to send or fail this frame: it completes every frame it takes and
    // fails the queued ones when it stops, so the semaphore and `result` (on this stack) stay
    // in use until then. Once it has stopped, nothing touches them and the queue cleanup frees
    // the buffer.
    while (xSemaphoreTake(done_sem, pdMS_TO_TICKS(100)) != pdTRUE) {
        if (xEventGroupGetBits(event_group_) & kEventTxTaskDone) {
            if (xSemaphoreTake(done_sem, 0) == pdTRUE) {
                break;
            }
            vSemaphoreDelete(done_sem);
            return ESP_ERR_INVALID_STATE;
        }
    }

    vSemaphoreDelete(done_sem);
    return result;
}

// Process frame data received via DMA
void UartEthModem::ProcessReceivedFrame(uint8_t* data, size_t size) {
    if (size < sizeof(FrameHeader)) {
        return;
    }

    // Parse header from DMA buffer
    FrameHeader* header = reinterpret_cast<FrameHeader*>(data);

    // Validate checksum
    if (!header->ValidateChecksum()) {
        ESP_LOGW(kTag, "Invalid checksum, raw: %02x %02x %02x %02x",
                 header->raw[0], header->raw[1], header->raw[2], header->raw[3]);
        return;
    }

    uint16_t payload_len = header->GetPayloadLength();
    if (sizeof(FrameHeader) + payload_len > size) {
        ESP_LOGW(kTag, "Incomplete frame: expected %u, got %u",
                 static_cast<unsigned>(sizeof(FrameHeader) + payload_len), static_cast<unsigned>(size));
        return;
    }

    // Get payload pointer (data is in DMA buffer, need to copy for ownership)
    uint8_t* payload = data + sizeof(FrameHeader);

    // Handle frame based on type
    if (header->GetType() == FrameType::kEthernet) {
        // For Ethernet frames, we need to copy data since HandleEthFrame takes ownership
        uint8_t* payload_copy = static_cast<uint8_t*>(malloc(payload_len));
        if (payload_copy) {
            memcpy(payload_copy, payload, payload_len);
            HandleEthFrame(payload_copy, payload_len);
        } else {
            ESP_LOGE(kTag, "Failed to allocate RX buffer");
        }
    } else if (header->GetType() == FrameType::kAtCommand) {
        // For AT responses, we can use the data in place (it will be copied in HandleAtResponse)
        HandleAtResponse(reinterpret_cast<char*>(payload), payload_len);
    }
}

void UartEthModem::HandleEthFrame(uint8_t* data, size_t length) {
    if (!handshake_done_.load()) {
        // Check for handshake ACK
        if (length >= sizeof(kHandshakeAck) && memcmp(data, kHandshakeAck, sizeof(kHandshakeAck)) == 0) {
            handshake_done_ = true;
            xEventGroupSetBits(event_group_, kEventHandshakeDone);
        }
        free(data);
        return;
    }

    // Forward to iot_eth stack
    if (mediator_) {
        // Note: mediator->stack_input takes ownership of data (frees it)
        mediator_->stack_input(mediator_, data, length);
    } else {
        free(data);
    }
}

void UartEthModem::HandleAtResponse(const char* data, size_t length) {
    std::string response(data, length);

    // Parse URC or response
    ParseAtResponse(response);

    if (!waiting_for_at_response_) {
        return;
    }

    // Only signal completion for final AT responses (OK/ERROR), not for URCs like ECRDY
    if (response.find("OK") != std::string::npos || response.find("ERROR") != std::string::npos) {
        at_command_response_ = response;
        xEventGroupSetBits(event_group_, kEventAtResponse);
    }
}

esp_err_t UartEthModem::SendAtWithRetry(const std::string& cmd, std::string& response, uint32_t timeout_ms, int max_retries) {
    esp_err_t ret = ESP_FAIL;
    for (int i = 0; i < max_retries; i++) {
        // Check stop flag before each retry
        if (stop_flag_.load()) {
            return ESP_ERR_INVALID_STATE;
        }
        ret = SendAt(cmd, response, timeout_ms);
        if (ret == ESP_OK) {
            return ESP_OK;
        }
        if (i < max_retries - 1) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    return ret;
}

// The registration state of +CEREG (query response or URC); a change wakes the init task.
void UartEthModem::ParseAtResponse(const std::string& response) {
    auto cereg_pos = response.find("+CEREG:");
    if (cereg_pos == std::string::npos) {
        return;
    }
    const char* text = response.c_str() + cereg_pos;
    int n = 0, stat = -1;
    char tac[16] = {0}, ci[16] = {0};
    int act = 0;

    // The first full match wins (each one sets stat again)
    const bool parsed =
        // Format 1: +CEREG: n,stat,"tac","ci",act (query response)
        sscanf(text, "+CEREG: %d,%d,\"%15[^\"]\",\"%15[^\"]\",%d", &n, &stat, tac, ci, &act) == 5 ||
        // Format 2: +CEREG: stat,"tac","ci",act (URC)
        sscanf(text, "+CEREG: %d,\"%15[^\"]\",\"%15[^\"]\",%d", &stat, tac, ci, &act) == 4 ||
        // Format 3: +CEREG: n,stat (query response)
        sscanf(text, "+CEREG: %d,%d", &n, &stat) == 2 ||
        // Format 4: +CEREG: stat (URC)
        sscanf(text, "+CEREG: %d", &stat) == 1;
    if (!parsed) {
        return;
    }
    if (cereg_stat_.exchange(stat) != stat) {
        xEventGroupSetBits(event_group_, kEventWake);
    }
}

esp_err_t UartEthModem::AtDetect() {
    std::string resp;
    // The vendor timing: AT four times, 500 ms each, at the configured rate, then at the others.
    // A repeated detection (RunLink) starts over at the configured rate.
    uart_set_baudrate(config_.uart_num, config_.baud_rate);
    if (SendAtWithRetry("AT", resp, 500, 4) == ESP_OK) {
        detect_baud_rate_ = config_.baud_rate;
        detected_ = true;
        return ESP_OK;
    }
    static constexpr int kBaudRates[] = {2000000, 3000000};
    for (const int rate : kBaudRates) {
        if (rate == config_.baud_rate || stop_flag_.load()) {
            continue;
        }
        uart_set_baudrate(config_.uart_num, rate);
        ESP_LOGI(kTag, "Trying baud rate: %d", rate);
        if (SendAtWithRetry("AT", resp, 500, 4) == ESP_OK) {
            detect_baud_rate_ = rate;
            detected_ = true;
            ESP_LOGI(kTag, "Detected baud rate: %d", detect_baud_rate_);
            return ESP_OK;
        }
    }
    return ESP_FAIL;
}

// Set MRDY level
void UartEthModem::SetMrdy(MrdyLevel level) {
    bool is_low = (level == MrdyLevel::Low);
    gpio_set_level(config_.mrdy_pin, is_low ? 0 : 1);
    mrdy_is_low_.store(is_low);
}

// Check if SRDY is low (slave is busy/has data)
bool UartEthModem::IsSrdyLow() {
    return gpio_get_level(config_.srdy_pin) == 0;
}

// Send ACK pulse: MRDY high for 50us
void UartEthModem::SendAckPulse() {
    // MRDY: low -> high (50us) -> low
    SetMrdy(MrdyLevel::High);  // High
    esp_rom_delay_us(kAckPulseUs);
    SetMrdy(MrdyLevel::Low);   // Low (back to busy)
}

// Configure SRDY interrupt type
// for_wakeup: true = LOW_LEVEL (for light sleep wakeup), false = edge detection
void UartEthModem::ConfigureSrdyInterrupt(bool for_wakeup) {
    if (for_wakeup) {
        // LOW_LEVEL trigger for light sleep wakeup
        gpio_set_intr_type(config_.srdy_pin, GPIO_INTR_LOW_LEVEL);
    } else {
        // Any edge: SRDY going low (slave wakes) or high (slave ACK or entering sleep)
        gpio_set_intr_type(config_.srdy_pin, GPIO_INTR_ANYEDGE);
    }
    gpio_intr_enable(config_.srdy_pin);
}

// ISR handler for SRDY pin changes
// NOTE: Must stay IRAM-safe (gpio_ll + the pin copy in this object + FreeRTOS FromISR only).
// The GPIO ISR service is installed without ESP_INTR_FLAG_IRAM: while the flash cache is off the
// driver masks this ISR, which avoids cache errors and long manual interrupt locks.
void IRAM_ATTR UartEthModem::SrdyIsrHandler(void* arg) {
    auto* self = static_cast<UartEthModem*>(arg);
    BaseType_t xHigherPriorityTaskWoken = pdFALSE;

    const gpio_num_t pin = self->srdy_pin_isr_;

    // Disable interrupt to avoid repeated triggers (IRAM-safe)
    gpio_ll_intr_disable(&GPIO, pin);

    // Determine event type based on current SRDY level (IRAM-safe)
    const int level = gpio_ll_get_level(&GPIO, pin);

    Event event;
    event.type = (level == 0) ? EventType::SrdyLow : EventType::SrdyHigh;
    event.rx_buffer = nullptr;

    xQueueSendFromISR(self->event_queue_, &event, &xHigherPriorityTaskWoken);

    // Set event group bit for SRDY high (used by WaitForSrdyAck)
    xEventGroupSetBitsFromISR(self->event_group_, kEventSrdyHigh, &xHigherPriorityTaskWoken);

    if (xHigherPriorityTaskWoken) {
        portYIELD_FROM_ISR();
    }
}

void UartEthModem::IpEventHandler(void* arg, esp_event_base_t event_base,
                                  int32_t event_id, void* event_data) {
    auto* self = static_cast<UartEthModem*>(arg);
    if (event_base != IP_EVENT || event_id != IP_EVENT_ETH_GOT_IP) {
        return;
    }
    const auto* event = static_cast<const ip_event_got_ip_t*>(event_data);
    if (event && event->esp_netif != self->eth_netif_) {
        return;
    }
    // Network is ready now: the init task reports it
    self->got_ip_ = true;
    xEventGroupSetBits(self->event_group_, kEventWake);
}

void UartEthModem::CleanupResources() {
    DeinitIotEth();

    // Cleanup UHCI controller
    uart_uhci_.Deinit();

    // Cleanup reassembly buffer
    if (reassembly_buffer_) {
        free(reassembly_buffer_);
        reassembly_buffer_ = nullptr;
    }
    reassembly_size_ = 0;
    reassembly_expected_ = 0;

    // Cleanup TX queue (free any pending frames; their senders have returned)
    if (tx_queue_) {
        TxFrame frame;
        while (xQueueReceive(tx_queue_, &frame, 0) == pdTRUE) {
            free(frame.data);
        }
        vQueueDelete(tx_queue_);
        tx_queue_ = nullptr;
    }

    // Cleanup event queue
    if (event_queue_) {
        Event event;
        while (xQueueReceive(event_queue_, &event, 0) == pdTRUE) {
            // No dynamic data in events now
        }
        vQueueDelete(event_queue_);
        event_queue_ = nullptr;
    }

    // Cleanup GPIO and UART
    DeinitGpio();
    DeinitUart();
}

#endif  // FREEINK_DEVICE_METALIO_EINK4
