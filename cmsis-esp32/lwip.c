#include "lwip.h"
#include "lwipopts.h"
#include "cmsis_os.h"
#include "sdkconfig.h"
#include "lwip/sys.h"
#include "arch/sys_arch.h"
#include <stdio.h>

/*
 * embeddedRTPS calls the lwIP raw API (udp_new, udp_bind, udp_sendto,
 * igmp_joingroup, ...) from its own threads and the application's tasks, and
 * wraps each call in LOCK_TCPIP_CORE()/UNLOCK_TCPIP_CORE(). Its lwipopts.h
 * maps those to sys_lock_tcpip_core()/sys_unlock_tcpip_core() below.
 *
 * The raw API is only safe while the caller holds the lock that ESP-IDF's
 * tcpip thread holds whenever it runs lwIP, so these take that lock, with the
 * same steps as ESP-IDF's own LOCK_TCPIP_CORE()/UNLOCK_TCPIP_CORE()
 * (components/lwip/port/include/lwipopts.h), including the holder mark that
 * CONFIG_LWIP_CHECK_THREAD_SAFETY checks. A mutex of our own would not stop
 * the tcpip thread, and lwIP would run in two tasks at once.
 *
 * The lock exists only with CONFIG_LWIP_TCPIP_CORE_LOCKING=y, which the
 * Kconfig of this component selects.
 */
#if !CONFIG_LWIP_TCPIP_CORE_LOCKING
#error "mros2-esp32 needs CONFIG_LWIP_TCPIP_CORE_LOCKING=y"
#endif

extern sys_mutex_t lock_tcpip_core;

void MX_LWIP_Init(void)
{
  return;
}

void sys_lock_tcpip_core(void)
{
  sys_mutex_lock(&lock_tcpip_core);
  sys_thread_tcpip(LWIP_CORE_LOCK_MARK_HOLDER);
}

void sys_unlock_tcpip_core(void)
{
  sys_thread_tcpip(LWIP_CORE_LOCK_UNMARK_HOLDER);
  sys_mutex_unlock(&lock_tcpip_core);
}
