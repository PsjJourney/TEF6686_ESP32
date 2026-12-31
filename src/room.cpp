// The radio has little memory left with Wi-Fi on, and most code (the libraries too) does not check whether it gets what it asks for. The
// sound over Wi-Fi is the one that can do without: what it sends waits in memory until the listener has it, 6 to 15 kB. So whoever finds
// no memory makes it hold its breath, waits until that is sent, and tries again. The linker puts these in the place of the
// normal functions (tools/protect.py), so the libraries are covered as well.
#include "room.h"
#include <Arduino.h>
#include <new>
#include <esp_heap_caps.h>
#include <esp_wifi.h>
#include <lwip/tcpip.h>
#include <lwip/priv/tcp_priv.h>

extern "C" {
void *__real_malloc(size_t bytes);
void *__real_calloc(size_t n, size_t bytes);
void *__real_realloc(void *p, size_t bytes);
esp_err_t __real_esp_wifi_init(const wifi_init_config_t *config);
}
extern TaskHandle_t loopTaskHandle;

volatile uint32_t memoryShort = 0, memoryWaits = 0, memoryFailed = 0;
volatile bool memoryHeld = false;                                   // The sound holds some that comes free
static const uint8_t TRIES = 60;                                    // Of 5 ms: longer than the network takes for what waits

// Only the main task waits. The tasks of the network are the ones that give the memory back, they must go on. And not while the main task does
// work of the network itself: it has the lock of that then, and lwIP can do without the memory
static bool __attribute__((noinline)) Wait(size_t bytes, uint8_t tries) {
  if (!bytes) return false;
  if (!memoryHeld || tries >= TRIES || xPortInIsrContext() || !xPortCanYield() || xTaskGetCurrentTaskHandle() != loopTaskHandle || sys_thread_tcpip(LWIP_CORE_LOCK_QUERY_HOLDER) ||
      bytes > heap_caps_get_free_size(MALLOC_CAP_8BIT) + 20000) {
    memoryFailed = memoryFailed + 1;
    return false;
  }
  memoryShort = max(1UL, millis());
  memoryWaits = memoryWaits + 1;
  vTaskDelay(pdMS_TO_TICKS(5));
  return true;
}

extern "C" void *__wrap_malloc(size_t bytes) {
  void *p;
  for (uint8_t i = 0; !(p = __real_malloc(bytes)) && Wait(bytes, i); i++) {}
  return p;
}

extern "C" void *__wrap_calloc(size_t n, size_t bytes) {
  void *p;
  for (uint8_t i = 0; !(p = __real_calloc(n, bytes)) && Wait(n * bytes, i); i++) {}
  return p;
}

extern "C" void *__wrap_realloc(void *old, size_t bytes) {
  void *p;
  for (uint8_t i = 0; !(p = __real_realloc(old, bytes)) && Wait(bytes, i); i++) {}
  return p;
}

bool MakeRoom(size_t bytes) {
  for (uint8_t i = 0; heap_caps_get_free_size(MALLOC_CAP_8BIT) < bytes; i++) if (!Wait(1, i)) return false;
  return true;
}

// "new" without memory ends the program, so it waits until there is some, whatever took it. Not for ever: a restart is better than that
static void NoMemory() {
  static uint32_t since = 0, last = 0;
  const uint32_t now = millis();
  if (now - last > 200) since = now;
  last = now;
  memoryShort = max((uint32_t)1, now);
  if (now - since > 20000) abort();
  vTaskDelay(pdMS_TO_TICKS(5));
}

void MemoryBegin() {
  std::set_new_handler(NoMemory);
}

// What was sent to somebody who went away without a word stays in memory and is sent again for minutes, also after the connection was closed
// here. A few of those took all there was. Runs in the task of the network, which owns the list
volatile uint32_t memoryGone = 0;

static void Gone(void *) {
  for (tcp_pcb *p = tcp_active_pcbs; p;) {
    tcp_pcb *const next = p->next;
    const bool closed = !p->callback_arg && (p->state == FIN_WAIT_1 || p->state == CLOSING || p->state == LAST_ACK);   // Nobody here has it any more
    // One in use gets about a minute without a sign of life. XDR-GTK takes one listener only, so a dead one kept everybody out for minutes
    if (p->nrtx >= (closed ? 3 : 5)) {
      tcp_abort(p);
      memoryGone = memoryGone + 1;
      p = tcp_active_pcbs;                                          // Other connections may have gone with it
    } else {
      p = next;
    }
  }
}

// "~V15": who holds the memory of the network
void ShowConnections() {
  LOCK_TCPIP_CORE();
  for (tcp_pcb *p = tcp_active_pcbs; p; p = p->next) {
    uint32_t waits = 0, early = 0;
    for (pbuf *b = p->refused_data; b; b = b->next) waits += b->len;
    for (tcp_seg *s = p->ooseq; s; s = s->next) early += s->len;
    Serial.printf("~tcp %u from %u state %u owner %d sends %u again %u window %u refused %u early %u idle %u\n", p->local_port, p->remote_port, p->state, p->callback_arg != nullptr, p->snd_queuelen,
                  p->nrtx, p->rcv_wnd, (unsigned)waits, (unsigned)early, (unsigned)((tcp_ticks - p->tmr) / 2));
  }
  unsigned n = 0;
  for (tcp_pcb *p = tcp_tw_pcbs; p; p = p->next) n++;
  UNLOCK_TCPIP_CORE();
  Serial.printf("~tcp waiting %u\n", n);
}

void FreeGone() {
  tcpip_try_callback(Gone, nullptr);
}

// The driver may hold 32 packets of 1.6 kB each way, more than all the free memory. When it runs out Wi-Fi stops for good
extern "C" esp_err_t __wrap_esp_wifi_init(const wifi_init_config_t *config) {
  wifi_init_config_t c = *config;
  c.dynamic_rx_buf_num = min(c.dynamic_rx_buf_num, 16);
  c.dynamic_tx_buf_num = min(c.dynamic_tx_buf_num, 16);
  return __real_esp_wifi_init(&c);
}
