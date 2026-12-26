// port.h on an STM32WBA54 or an STM32WBA5MMG module (wba.cmake builds it for
// each), on top of ST's example BLE_BeaconHCI from STM32CubeWBA, whose files
// are compiled as they are (see ../README.md): its start-up brings up clocks,
// RTC, timer server, sequencer, low power manager and the Bluetooth LE link
// layer, and at the end of that calls IBeacon_Process(), which is here and
// starts our application.
//
// Nothing here calls ST's HAL. What is ours of the processor (pins, UARTs,
// SPI, flash) is in the power.wba_* modules, by its registers; this file is
// what has to go through ST's code because that code owns it: the radio, the
// timer server and the sequencer, the low power manager, the ADC it shares
// with the radio's temperature measurement, and its log port.
#include <string.h>

#include "stm32wbaxx.h"
#include "app_conf.h"
#include "app_ble.h"
#include "ble_core.h"
#include "svc_ctl.h"
#include "stm32_seq.h"
#include "stm32_timer.h"
#include "stm32_lpm.h"
#include "stm32_lpm_if.h"
#include "adc_ctrl.h"
#include "stm32wbaxx_ll_adc.h"
#include "port.h"

// the sequencer task of a beacon kind we do not build: ours now
#define TASK_TICK (1U << CFG_TASK_EDDYSTONE_TLML_REQ_ID)

// ---- start, tick, sleep -------------------------------------------------------
static UTIL_TIMER_Object_t tick_timer;
static SVCCTL_EvtAckStatus_t radio_event(void* packet);

static void tick_task(void) { app_tick(); }
static void tick_timer_callback(void* argument) {
    (void)argument;
    UTIL_SEQ_SetTask(TASK_TICK, CFG_SEQ_PRIO_0);
}

tBleStatus IBeacon_Process(void) {
    SVCCTL_RegisterHandler(radio_event);
    UTIL_SEQ_RegTask(TASK_TICK, UTIL_SEQ_RFU, tick_task);
    UTIL_TIMER_Create(&tick_timer, 1000, UTIL_TIMER_PERIODIC, tick_timer_callback, NULL);
    app_init();
    UTIL_TIMER_Start(&tick_timer);
    return BLE_STATUS_SUCCESS;
}

uint32_t port_ms(void) { return UTIL_TIMER_GetCurrentTime(); }

void port_tick_period(uint32_t ms) {
    static uint32_t period = 1000;
    if (ms == period) return;
    period = ms;
    UTIL_TIMER_StartWithPeriod(&tick_timer, ms);
}

// The bootloader's flag is the first word of the RAM, which the linker script keeps free
void port_enter_bootloader(void) {
    __disable_irq();
    *(volatile uint32_t*)0x20000000UL = 0xB007UL;
    NVIC_SystemReset();
}

void port_allow_stop(bool allow) {
    UTIL_LPM_SetMaxMode(1U << CFG_LPM_APP, allow ? UTIL_LPM_MAX_MODE : UTIL_LPM_SLEEP_MODE);
}

bool port_random(uint32_t* value) {
    uint8_t bytes[8];
    *value = 0;
    for (int tries = 0; tries < 3; tries++) {
        if (hci_le_rand(bytes) == BLE_STATUS_SUCCESS) {
            memcpy(value, bytes, sizeof *value);
            return true;
        }
    }
    return false;
}

// With -nostartfiles (the llvm build) the C library's start-up still calls these
void __attribute__((weak)) _init(void) {}
void __attribute__((weak)) _fini(void) {}

// ---- the wake-up lines ---------------------------------------------------------------
// An edge on a pin the board's table made a wake-up line (power.wba_gpio):
// the processor is awake by it, and the application's tick runs at once.
static void wake_line(uint32_t line) {
    EXTI->RPR1 = 1U << line;
    EXTI->FPR1 = 1U << line;
    UTIL_SEQ_SetTask(TASK_TICK, CFG_SEQ_PRIO_0);
}
void EXTI0_IRQHandler(void) { wake_line(0); }
void EXTI1_IRQHandler(void) { wake_line(1); }
void EXTI2_IRQHandler(void) { wake_line(2); }
void EXTI3_IRQHandler(void) { wake_line(3); }
void EXTI4_IRQHandler(void) { wake_line(4); }
void EXTI5_IRQHandler(void) { wake_line(5); }
void EXTI6_IRQHandler(void) { wake_line(6); }
void EXTI7_IRQHandler(void) { wake_line(7); }
void EXTI8_IRQHandler(void) { wake_line(8); }
void EXTI9_IRQHandler(void) { wake_line(9); }
void EXTI10_IRQHandler(void) { wake_line(10); }
void EXTI11_IRQHandler(void) { wake_line(11); }
void EXTI12_IRQHandler(void) { wake_line(12); }
void EXTI13_IRQHandler(void) { wake_line(13); }
void EXTI14_IRQHandler(void) { wake_line(14); }
void EXTI15_IRQHandler(void) { wake_line(15); }

// ---- analog -----------------------------------------------------------------------------
// The ADC is shared with the radio's temperature measurement through ST's
// ADC controller; this is our request, as theirs but for channel 8 (PA1).
static ADCCTRL_Handle_t adc_request = {
    .Uid = 0x00,
    .State = ADCCTRL_HANDLE_NOT_REG,
    .InitConf = {.ConvParams = {.TriggerFrequencyMode = LL_ADC_TRIGGER_FREQ_LOW,
                                .Resolution = LL_ADC_RESOLUTION_12B,
                                .DataAlign = LL_ADC_DATA_ALIGN_RIGHT,
                                .TriggerStart = LL_ADC_REG_TRIG_SOFTWARE,
                                .TriggerEdge = LL_ADC_REG_TRIG_EXT_RISING,
                                .ConversionMode = LL_ADC_REG_CONV_SINGLE,
                                .DmaTransfer = LL_ADC_REG_DMA_TRANSFER_NONE,
                                .Overrun = LL_ADC_REG_OVR_DATA_OVERWRITTEN,
                                .SamplingTimeCommon1 = LL_ADC_SAMPLINGTIME_814CYCLES_5,    // megohm dividers
                                .SamplingTimeCommon2 = LL_ADC_SAMPLINGTIME_1CYCLE_5},
                 .SeqParams = {.Setup = LL_ADC_REG_SEQ_CONFIGURABLE, .Length = LL_ADC_REG_SEQ_SCAN_DISABLE, .DiscMode = LL_ADC_REG_SEQ_DISCONT_1RANK},
                 .LowPowerParams = {.AutoPowerOff = DISABLE, .AutonomousDPD = LL_ADC_LP_AUTONOMOUS_DPD_DISABLE}},
    .ChannelConf = {{.Channel = LL_ADC_CHANNEL_8, .Rank = LL_ADC_REG_RANK_1, .SamplingTime = LL_ADC_SAMPLINGTIME_COMMON_1}},
};

uint16_t port_adc_mv(void) {
    int16_t raw = 0;
    if (adc_request.State == ADCCTRL_HANDLE_NOT_REG && ADCCTRL_RegisterHandle(&adc_request) != ADCCTRL_OK) return 0;
    if (ADCCTRL_RequestIpState(&adc_request, ADC_ON) != ADCCTRL_OK) return 0;
    if (ADCCTRL_RequestValues(&adc_request, &raw) != ADCCTRL_OK) raw = 0;
    ADCCTRL_RequestIpState(&adc_request, ADC_OFF);
    return (uint16_t)((uint32_t)(raw < 0 ? 0 : raw) * 3000U / 4095U);
}

// ---- the console: ST's log, which has USART1 on PB12 / PA8 at 115200 baud ------------------
#if (CFG_LOG_SUPPORTED != 0)
#include "stm32_adv_trace.h"

static volatile char console_queue[128];
static volatile uint32_t console_head, console_tail;

// from the UART's interrupt, a character at a time
static void console_received(uint8_t* data, uint16_t size, uint8_t error) {
    (void)error;
    for (uint16_t k = 0; k < size; k++) {
        if (console_head - console_tail < sizeof console_queue) {
            console_queue[console_head % sizeof console_queue] = (char)data[k];
            console_head++;
        }
    }
    UTIL_SEQ_SetTask(TASK_TICK, CFG_SEQ_PRIO_0);
}

// (ST's start-up has started its own reader of this port, which does nothing here: ours takes its place)
void port_console_init(void) { UTIL_ADV_TRACE_StartRxProcess(console_received); }

void port_console_write(const char* text, size_t length) { UTIL_ADV_TRACE_Send((const uint8_t*)text, (uint16_t)length); }

bool port_console_read(char* c) {
    if (console_tail == console_head) return false;
    *c = console_queue[console_tail % sizeof console_queue];
    console_tail++;
    return true;
}
#endif

// ---- radio --------------------------------------------------------------------------------
#define COMPANY 0xFFFFU     // "manufacturer data" of nobody: the Bluetooth number for tests and in-house use

void port_radio_address(uint8_t address[6]) { memcpy(address, BleGetBdAddress(), 6); }

static uint16_t radio_units(uint32_t ms) {      // of 0.625 ms
    const uint32_t units = ms * 8U / 5U;
    return (uint16_t)(units < 0x20U ? 0x20U : units > 0x4000U ? 0x4000U
                                                              : units);
}

void port_radio_send(const uint8_t* frame, uint8_t length, uint16_t interval_ms) {
    static bool sending;
    static uint16_t interval;
    static const uint8_t nobody[6] = {0};
    uint8_t data[31];
    if (length == 0 || length > 24) {
        if (sending) hci_le_set_advertising_enable(0);
        sending = false;
        return;
    }
    data[0] = 2;            // flags: discoverable for ever, Bluetooth LE only
    data[1] = 0x01;
    data[2] = 0x06;
    data[3] = (uint8_t)(length + 3);
    data[4] = 0xFF;         // manufacturer data
    data[5] = (uint8_t)(COMPANY & 0xFFU);
    data[6] = (uint8_t)(COMPANY >> 8);
    memcpy(data + 7, frame, length);
    if (sending && interval != interval_ms) {
        hci_le_set_advertising_enable(0);
        sending = false;
    }
    if (!sending) {
        const uint16_t units = radio_units(interval_ms);
        // not connectable, not scannable (3), our own public address (0), all three channels (7), from anybody (0)
        hci_le_set_advertising_parameters(units, units, 3, 0, 0, nobody, 7, 0);
    }
    hci_le_set_advertising_data((uint8_t)(7 + length), data);
    if (!sending) hci_le_set_advertising_enable(1);
    sending = true;
    interval = interval_ms;
}

void port_radio_listen(const uint8_t peer[6], uint16_t interval_ms, uint16_t window_ms) {
    static bool listening;
    if (listening) hci_le_set_scan_enable(0, 0);
    listening = false;
    if (peer == NULL || window_ms == 0) return;
    hci_le_clear_filter_accept_list();
    hci_le_add_device_to_filter_accept_list(0, peer);
    // passive (0), our public address (0), only what is on the list (1)
    hci_le_set_scan_parameters(0, radio_units(interval_ms), radio_units(window_ms > interval_ms ? interval_ms : window_ms), 0, 1);
    hci_le_set_scan_enable(1, 0);       // every packet, repeats too: each one is news
    listening = true;
}

// An advertising report, as the link layer sends it up:
//   0x04, 0x3E (LE meta event), length, 0x02 (advertising report), number of reports,
//   then for each: kind, address type, address (6), data length, data, rssi
static SVCCTL_EvtAckStatus_t radio_event(void* packet) {
    const uint8_t* p = (const uint8_t*)packet;
    if (p[1] != HCI_LE_META_EVT_CODE || p[3] != HCI_LE_ADVERTISING_REPORT_SUBEVT_CODE) return SVCCTL_EvtNotAck;
    const uint8_t* end = p + 3 + p[2];
    const uint8_t* report = p + 5;
    for (uint8_t n = p[4]; n > 0 && report + 9 <= end; n--) {
        const uint8_t length = report[8];
        const uint8_t* data = report + 9;
        if (data + length + 1 > end) break;
        // the parts of the advertisement: length, kind, content
        for (uint8_t at = 0; at + 1 < length && data[at] != 0 && at + data[at] < length; at = (uint8_t)(at + data[at] + 1)) {
            if (data[at + 1] == 0xFF && data[at] >= 3 && data[at + 2] == (COMPANY & 0xFFU) && data[at + 3] == (COMPANY >> 8)) {
                app_radio_received(data + at + 4, (uint8_t)(data[at] - 3), (int8_t)data[length]);
            }
        }
        report = data + length + 1;
    }
    return SVCCTL_EvtAckFlowEnable;
}
