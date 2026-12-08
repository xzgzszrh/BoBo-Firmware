#include "HalInputWait.h"

#if FREEINK_DEVICE_METALIO_EINK4 || FREEINK_DEVICE_METALIO_EINK4PLUS
#include <BoardConfig.h>
#include <driver/gpio.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

namespace halinputwait {
namespace {
StaticSemaphore_t storage;
SemaphoreHandle_t edges;

void IRAM_ATTR edge(void*) {
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(edges, &wake);
  if (wake) portYIELD_FROM_ISR();
}

bool watch(int pin, gpio_int_type_t type) {
  const auto io = static_cast<gpio_num_t>(pin);
  return gpio_set_intr_type(io, type) == ESP_OK && gpio_isr_handler_add(io, edge, nullptr) == ESP_OK;
}

#if FREEINK_DEVICE_METALIO_EINK4PLUS
void forwardExpander(void*) {
  // The board owns GPIO2's ISR; consume its existing, latched semaphore rather
  // than replacing the handler. No I2C transactions in this task or the ISR.
  for (;;) {
    if (mplus_io_wait_irq(60000)) xSemaphoreGive(edges);
  }
}
#endif

bool start() {
  edges = xSemaphoreCreateBinaryStatic(&storage);
  if (!edges) return false;
  const auto err = gpio_install_isr_service(0);
  if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;
  if (!watch(BoardConfig::ACTIVE.input.confirm, GPIO_INTR_ANYEDGE)) return false;
#if FREEINK_DEVICE_METALIO_EINK4PLUS
  return watch(BoardConfig::ACTIVE.touch.irq, GPIO_INTR_NEGEDGE) &&
         xTaskCreate(forwardExpander, "input_irq", 2048, nullptr, 2, nullptr) == pdPASS;
#else
  // The CST816S owns its falling-edge handler; its sticky flag is still sampled.
  return watch(BoardConfig::ACTIVE.input.power, GPIO_INTR_ANYEDGE) &&
         watch(freeink::metalio::EXPANDER_INT_GPIO, GPIO_INTR_NEGEDGE);
#endif
}
}  // namespace

bool supported() {
  static const bool ready = start();
  return ready;
}

bool wait(uint32_t milliseconds) {
  return xSemaphoreTake(edges, pdMS_TO_TICKS(milliseconds) ?: 1) == pdTRUE;
}
}  // namespace halinputwait
#endif
