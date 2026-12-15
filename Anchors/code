/*
 * anchor.c : Fixed anchor node of the RSSI tracking system
 *
 * Role:
 *  - Joins the RPL network created by the border router (root)
 *  - Listens for UDP beacons sent by the mobile node (tag)
 *  - Measures the RSSI of each received beacon
 *  - Sends a JSON report to the root (-> Raspberry Pi -> MQTT)
 *
 * Beacon format (mobile -> anchor): "BEACON,<tag_id>,<seq>"
 * Report format (anchor -> root):   {"a":<anchor_id>,"t":<tag_id>,"seq":<seq>,"rssi":<dBm>}
 */
#include "contiki.h"
#include <stdio.h>
#include <string.h>
#include "leds.h"
#include "net/routing/routing.h"
#include "net/netstack.h"
#include "net/packetbuf.h"
#include "net/linkaddr.h"
#include "net/ipv6/simple-udp.h"
#include "net/ipv6/uiplib.h"

#define SERVER_PORT   5678   /* Root port (Raspberry Pi / border router)  */
#define REPORT_PORT   8765   /* Local port used to send reports           */
#define BEACON_PORT   8766   /* Local port listening for mobile beacons   */

#define ANCHOR_ID     1      /* <-- change for each anchor (1, 2, ...)    */

static struct simple_udp_connection report_conn;
static struct simple_udp_connection beacon_conn;

PROCESS(anchor_process, "Anchor process");
AUTOSTART_PROCESSES(&anchor_process);

/*---------------------------------------------------------------------------*/
/* Read the RSSI (in dBm) of the last received frame */
static int
get_last_rssi(void)
{
  /* Method 1: packetbuf attribute (set by the radio driver on RX) */
  int rssi = (int)(int16_t)packetbuf_attr(PACKETBUF_ATTR_RSSI);

  /* Method 2 (fallback, if the Cookie driver does not fill the attribute):
   *   radio_value_t v;
   *   NETSTACK_RADIO.get_value(RADIO_PARAM_LAST_RSSI, &v);
   *   rssi = (int)v;
   */
  return rssi;
}
/*---------------------------------------------------------------------------*/
static void
beacon_rx_callback(struct simple_udp_connection *c,
                   const uip_ipaddr_t *source_addr,
                   uint16_t source_port,
                   const uip_ipaddr_t *dest_addr,
                   uint16_t dest_port,
                   const uint8_t *data, uint16_t datalen)
{
  char buf[32];
  char report[64];
  unsigned int tag_id = 0, seq = 0;
  uip_ipaddr_t root_addr;
  int rssi;

  /* Read the RSSI first: the packetbuf may be overwritten later */
  rssi = get_last_rssi();

  /* Copy with a '\0' terminator (UDP payloads are not null-terminated) */
  if(datalen >= sizeof(buf)) {
    datalen = sizeof(buf) - 1;
  }
  memcpy(buf, data, datalen);
  buf[datalen] = '\0';

  if(sscanf(buf, "BEACON,%u,%u", &tag_id, &seq) != 2) {
    printf("Invalid beacon: %s\n", buf);
    return;
  }

  printf("Beacon tag=%u seq=%u RSSI=%d dBm from ", tag_id, seq, rssi);
  uiplib_ipaddr_print(source_addr);
  printf("\n");

  /* Send the report to the root if the RPL network has been joined */
  if(NETSTACK_ROUTING.node_is_reachable()
     && NETSTACK_ROUTING.get_root_ipaddr(&root_addr)) {
    int len = snprintf(report, sizeof(report),
                       "{\"a\":%d,\"t\":%u,\"seq\":%u,\"rssi\":%d}",
                       ANCHOR_ID, tag_id, seq, rssi);
    simple_udp_sendto(&report_conn, report, len, &root_addr);
    leds_toggle(LEDS_GREEN);
  } else {
    printf("Root not reachable yet...\n");
  }
}
/*---------------------------------------------------------------------------*/
PROCESS_THREAD(anchor_process, ev, data)
{
  static struct etimer heartbeat;

  PROCESS_BEGIN();

  printf("Anchor %d started\n", ANCHOR_ID);

  /* Socket used to send reports to the root */
  simple_udp_register(&report_conn, REPORT_PORT, NULL, SERVER_PORT, NULL);

  /* Socket listening for beacons (remote port 0 = any source port) */
  simple_udp_register(&beacon_conn, BEACON_PORT, NULL, 0, beacon_rx_callback);

  etimer_set(&heartbeat, 10 * CLOCK_SECOND);

  while(1) {
    PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&heartbeat));
    printf("Anchor %d alive, RPL joined: %s\n", ANCHOR_ID,
           NETSTACK_ROUTING.node_is_reachable() ? "yes" : "no");
    leds_toggle(LEDS_RED);
    etimer_reset(&heartbeat);
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
