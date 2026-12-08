// Copyright 2025 Terrence
// SPDX-License-Identifier: Apache-2.0
// 78/uart-eth-modem 0.6.1 with the Metalio E-Ink 4 vendor changes, cut down for BoBoOS
// (lib/Cellular/NOTICE).

#pragma once

#include <atomic>
#include <mutex>
#include <string>

#include "../iot_eth/iot_eth.h"
#include "../iot_eth/iot_eth_netif_glue.h"
#include "../iot_eth/iot_eth_types.h"
#include "../uart_uhci/uart_uhci.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_err.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

/**
 * UART Ethernet modem driver for the NT26 4G module: Ethernet frames and AT commands share the
 * UART (UHCI DMA receive, MRDY/SRDY handshake), and the module's NAT appears as an esp_netif
 * Ethernet interface (its DHCP gives the address and DNS).
 *
 * MRDY/SRDY Protocol:
 *   - MRDY (Master Busy): AP -> Modem, low = busy/working, high = idle/can sleep
 *   - SRDY (Slave Busy): Modem -> AP, low = busy/has data, high = idle/can sleep
 *   - After sending a frame, wait for receiver's 50us high pulse as ACK
 *   - Idle timeout triggers PendingIdle state, then Idle when both are high
 *
 * The UHCI and SRDY interrupts read the object (neither is cache-safe: both wait out flash writes).
 */
class UartEthModem {
public:
    // Working state machine for low-power management
    enum class WorkingState {
        Idle,           // Both sides idle, DMA stopped
        PendingActive,  // Master wants to send, waiting for slave to wake up (SRDY low)
        Active,         // Active communication, DMA running
        PendingIdle,    // Master idle, waiting for slave to idle (SRDY high)
    };

    // MRDY signal levels
    enum class MrdyLevel {
        Low,
        High,
    };

    // Event types for the main task queue
    enum class EventType : uint8_t {
        None = 0,
        TxRequest,
        SrdyLow,
        SrdyHigh,
        RxData,
        Stop,
    };

    // Event structure for the unified event queue
    struct Event {
        EventType type;
        UartUhci::RxBuffer* rx_buffer;  // For RxData events
    };

    // kProbe only asks the module for AT, then idles until Stop(); kLink brings the data link
    // up and keeps watching SIM, registration and signal until Stop().
    enum class Mode : uint8_t { kProbe, kLink };

    // Reported to the callback from the init task. A state is reported when it changes.
    enum class Report : uint8_t {
        Detected,     // the module answered AT
        NotDetected,  // no answer at any baud rate: the tasks stop
        NoSim,
        Registering,  // searching, or registered while the data link comes up
        NoService,    // registration denied, or none within a minute
        Online,       // registered, and the netif has its address
        Failed,       // a setup step failed: the tasks stop
        Signal,       // value: AT+CSQ rssi (0-31, 99 = unknown)
        SimSlot,      // value: the SIM slot in use (kSimTray, kSimBuiltIn), once the radio is on
    };
    using ReportCallback = void (*)(Report report, int value, void* ctx);

    // SIM slots (AT+ECSIMCFG=SimSlot, kept by the module): the card tray (the vendor's 外置卡) and
    // the built-in card (内置卡). Config::sim_slot also takes kSimKeep (the module's slot as it is)
    // and kSimAuto (the tray when its card answers, else the built-in card).
    static constexpr int kSimKeep = -1;
    static constexpr int kSimTray = 0;
    static constexpr int kSimBuiltIn = 1;
    static constexpr int kSimAuto = 2;

    // Configuration
    struct Config {
        uart_port_t uart_num = UART_NUM_1;
        int baud_rate = 2000000;
        gpio_num_t tx_pin = GPIO_NUM_NC;
        gpio_num_t rx_pin = GPIO_NUM_NC;
        gpio_num_t mrdy_pin = GPIO_NUM_NC;   // Master Ready (DTR, low=busy)
        gpio_num_t srdy_pin = GPIO_NUM_NC;   // Slave Ready (RI, low=busy)
        size_t rx_buffer_count = 4;          // Number of DMA RX buffers
        size_t rx_buffer_size = 1600;        // Size of each DMA RX buffer
        int sim_slot = kSimKeep;             // link mode: the SIM slot (kSim*)
    };

    UartEthModem(const Config& config, ReportCallback callback, void* ctx);
    ~UartEthModem();

    // Non-copyable
    UartEthModem(const UartEthModem&) = delete;
    UartEthModem& operator=(const UartEthModem&) = delete;

    // Starts the tasks and returns; the AT sequence runs on the init task. settle_ms: wait
    // before the first AT (the module cold-starts after its rail came up).
    esp_err_t Start(Mode mode, uint32_t settle_ms = 0);

    // AT+CFUN=0 (radio off) when the module answered, then Stop().
    esp_err_t Shutdown();

    // Stops the tasks and releases the netif, DMA, UART and GPIO.
    esp_err_t Stop();

    // Send AT command synchronously (thread-safe). ESP_OK on OK, ESP_FAIL on ERROR.
    esp_err_t SendAt(const std::string& cmd, std::string& response, uint32_t timeout_ms = 1000);

private:
    // Frame type
    enum class FrameType : uint8_t {
        kEthernet = 0,
        kAtCommand = 1
    };

    // Frame header structure (4 bytes, compatible with original protocol)
    // Layout:
    //   Byte 0: payload_length[7:0]
    //   Byte 1: seq_no[7:4], payload_length[11:8]
    //   Byte 2: reserved[7:4], type[3:2], continue[1], flow_control[0]
    //   Byte 3: checksum
    struct FrameHeader {
        uint8_t raw[4];

        uint16_t GetPayloadLength() const {
            return raw[0] | ((raw[1] & 0x0F) << 8);
        }
        void SetPayloadLength(uint16_t len) {
            raw[0] = len & 0xFF;
            raw[1] = (raw[1] & 0xF0) | ((len >> 8) & 0x0F);
        }

        uint8_t GetSequence() const { return (raw[1] >> 4) & 0x0F; }
        void SetSequence(uint8_t seq) {
            raw[1] = (raw[1] & 0x0F) | ((seq & 0x0F) << 4);
        }

        // Flow control: 0 = XON (permit to send), 1 = XOFF (shall not send)
        bool GetFlowControl() const { return raw[2] & 0x01; }
        void SetFlowControl(bool xoff) {
            raw[2] = (raw[2] & 0xFE) | (xoff ? 1 : 0);
        }

        FrameType GetType() const {
            return static_cast<FrameType>((raw[2] >> 2) & 0x03);
        }
        void SetType(FrameType type) {
            raw[2] = (raw[2] & 0xF3) | ((static_cast<uint8_t>(type) & 0x03) << 2);
        }

        uint8_t GetChecksum() const { return raw[3]; }
        void SetChecksum(uint8_t sum) { raw[3] = sum; }

        uint8_t CalculateChecksum() const {
            uint32_t sum = raw[0] + raw[1] + raw[2];
            return static_cast<uint8_t>((sum >> 8) ^ sum ^ 0x03);
        }

        bool ValidateChecksum() const {
            return GetChecksum() == CalculateChecksum();
        }
        void UpdateChecksum() { SetChecksum(CalculateChecksum()); }
    } __attribute__((packed));

    static_assert(sizeof(FrameHeader) == 4, "FrameHeader must be 4 bytes");

    // TX frame structure (for queue)
    struct TxFrame {
        uint8_t* data;               // Header + payload, allocated with malloc
        size_t length;               // Total length including header
        SemaphoreHandle_t done_sem;  // Optional: signaled when transmission completes (for sync send)
        esp_err_t* result;           // Optional: pointer to store result (for sync send)
    };

    // Initialization and cleanup
    esp_err_t InitUart();
    esp_err_t InitGpio();
    esp_err_t InitIotEth();
    void DeinitUart();
    void DeinitGpio();
    void DeinitIotEth();

    // Tasks
    void MainTaskRun();
    void InitTaskRun();
    void TxTaskRun();  // Dedicated TX task for non-blocking transmit

    // Event handling
    void HandleEvent(const Event& event);
    void HandleSrdyLow();
    void HandleSrdyHigh();
    void HandleRxData(UartUhci::RxBuffer* buffer);
    void HandleIdleTimeout();

    // Working state machine
    void EnterPendingActiveState();  // Master initiates wakeup, wait for slave
    void EnterActiveState();
    void EnterPendingIdleState();
    void EnterIdleState();
    TickType_t CalculateNextTimeout();

    // UHCI DMA callbacks (called from ISR context, must be in IRAM)
    static bool IRAM_ATTR UhciRxCallbackStatic(const UartUhci::RxEventData& data, void* user_data);

    // Frame processing
    esp_err_t SendFrame(const uint8_t* data, size_t length, FrameType type);
    esp_err_t EnqueueTxFrame(const uint8_t* buf, size_t len);
    void ProcessReceivedFrame(uint8_t* data, size_t size);
    void HandleEthFrame(uint8_t* data, size_t length);
    void HandleAtResponse(const char* data, size_t length);

    // AT command helpers
    esp_err_t SendAtLocked(const std::string& cmd, std::string& response, uint32_t timeout_ms);
    esp_err_t SendAtWithRetry(const std::string& cmd, std::string& response, uint32_t timeout_ms, int max_retries);
    void ParseAtResponse(const std::string& response);

    // Init task
    esp_err_t AtDetect();
    void RunLink();
    esp_err_t ConfigureNetwork();
    esp_err_t StartDataLink();
    bool SelectSimSlot();
    int QuerySimSlot();
    bool SwitchSimSlot(int slot);
    int ProbeSim(uint32_t wait_ms);
    bool Pause(uint32_t ms);
    void Notify(Report report, int value = 0);
    void Fail(Report report);
    // Waits ms; false once Stop() was asked for. A wake (registration URC, address) ends it early.
    bool Sleep(uint32_t ms);

    // GPIO control (low level = busy)
    void SetMrdy(MrdyLevel level);
    bool IsSrdyLow();
    void SendAckPulse();
    void ConfigureSrdyInterrupt(bool for_wakeup);
    static void IRAM_ATTR SrdyIsrHandler(void* arg);

    // Resource cleanup
    void CleanupResources();

    // IP event handler
    static void IpEventHandler(void* arg, esp_event_base_t event_base,
                               int32_t event_id, void* event_data);

    // Configuration
    Config config_;
    ReportCallback callback_ = nullptr;
    void* callback_ctx_ = nullptr;
    Mode mode_ = Mode::kLink;
    uint32_t settle_ms_ = 0;
    // The ISR reads only this copy (the object is in internal RAM), never config_
    gpio_num_t srdy_pin_isr_ = GPIO_NUM_NC;
    int detect_baud_rate_ = 0;

    // Synchronization primitives
    QueueHandle_t event_queue_ = nullptr;
    std::mutex at_mutex_;
    EventGroupHandle_t event_group_ = nullptr;

    // UHCI DMA
    UartUhci uart_uhci_;

    // Frame reassembly buffer for incomplete frames
    static constexpr size_t kMaxFrameSize = 1600;
    uint8_t* reassembly_buffer_ = nullptr;
    size_t reassembly_size_ = 0;
    size_t reassembly_expected_ = 0;  // Expected total frame size (header + payload)

    // Task handles
    TaskHandle_t main_task_ = nullptr;
    TaskHandle_t init_task_ = nullptr;
    TaskHandle_t tx_task_ = nullptr;

    // TX queue for non-blocking transmit from LWIP
    QueueHandle_t tx_queue_ = nullptr;
    static constexpr size_t kTxQueueDepth = 32;  // Max pending TX frames

    // State flags (atomic for thread safety)
    std::atomic<bool> stop_flag_{false};
    std::atomic<bool> shutting_down_{false};  // Shutdown(): no AT but its own from here on
    std::atomic<bool> handshake_done_{false};
    std::atomic<bool> detected_{false};       // the module answered AT
    std::atomic<bool> got_ip_{false};
    std::atomic<int> cereg_stat_{0};
    std::atomic<uint8_t> seq_no_{0};
    Report last_report_ = Report::Signal;     // Signal = none yet (states only)

    // Working state machine
    std::atomic<WorkingState> working_state_{WorkingState::Idle};
    std::atomic<bool> mrdy_is_low_{false};
    int64_t last_activity_time_us_{0};
    static constexpr int64_t kIdleTimeoutMs = 500;
    static constexpr int64_t kAckTimeoutMs = 100;
    static constexpr int64_t kAckPulseUs = 50;

    uint8_t mac_addr_[6] = {0};

    // AT response handling
    std::string at_command_response_;
    bool waiting_for_at_response_ = false;

    // iot_eth related
    iot_eth_driver_t driver_{};
    iot_eth_handle_t eth_handle_ = nullptr;
    iot_eth_mediator_t* mediator_ = nullptr;
    iot_eth_netif_glue_handle_t glue_ = nullptr;
    esp_netif_t* eth_netif_ = nullptr;
    esp_event_handler_instance_t ip_event_handler_instance_ = nullptr;

    // Event bits
    static constexpr uint32_t kEventStart = (1 << 0);
    static constexpr uint32_t kEventHandshakeDone = (1 << 1);
    static constexpr uint32_t kEventStop = (1 << 2);
    static constexpr uint32_t kEventWake = (1 << 3);  // registration changed or address obtained
    static constexpr uint32_t kEventAtResponse = (1 << 4);
    static constexpr uint32_t kEventSrdyHigh = (1 << 7);
    static constexpr uint32_t kEventActiveState = (1 << 11);  // Set when entered active state with DMA ready

    static constexpr uint32_t kEventMainTaskDone = (1 << 8);
    static constexpr uint32_t kEventInitTaskDone = (1 << 10);
    static constexpr uint32_t kEventTxTaskDone = (1 << 12);

    static constexpr uint32_t kEventAllTasksDone =
            kEventMainTaskDone | kEventInitTaskDone | kEventTxTaskDone;

    // Timing constants
    static constexpr uint32_t kHandshakeTimeoutMs = 5000;
    static constexpr uint32_t kModemSleepTimeoutS = 3;
    // The init task's checks: every second while the link comes up, then every 30 s.
    static constexpr uint32_t kSettlingMs = 60000;
    static constexpr uint32_t kFastPollMs = 1000;
    static constexpr uint32_t kSlowPollMs = 30000;
    static constexpr uint32_t kSimWaitMs = 10000;  // CPIN not READY this long: no SIM

    // SRDY interrupt configuration constants
    static constexpr bool kSrdyInterruptForWakeup = true;   // Low level trigger for light sleep wakeup
    static constexpr bool kSrdyInterruptForAck = false;    // Edge detection for SRDY high (ACK)

    // Handshake magic bytes
    static constexpr uint8_t kHandshakeRequest[] = {
            0x53, 0x50, 0x49, 0x43, 0x02, 0x04, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00};
    static constexpr uint8_t kHandshakeAck[] = {0x53, 0x50, 0x49, 0x43, 0x01, 0x80};

    static constexpr const char* kTag = "UartEthModem";
};
