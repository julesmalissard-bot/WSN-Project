#include "contiki.h"
#include <stdio.h>
#include <string.h>
#include "dev/leds.h"
#include "net/ipv6/simple-udp.h"
#include "net/ipv6/uip.h"
#include "net/packetbuf.h"
#include "lib/random.h"

#define BEACON_PORT     8766
#define BEACON_INTERVAL (2 * CLOCK_SECOND)
#define BEACON_JITTER   (CLOCK_SECOND / 4)

static struct simple_udp_connection udp_conn;
static char my_id[5];

PROCESS(tag_process, "Tag beacon process");
AUTOSTART_PROCESSES(&tag_process);

static void
udp_rx_callback(struct simple_udp_connection *c,
                const uip_ipaddr_t *sender_addr,
                uint16_t sender_port,
                const uip_ipaddr_t *receiver_addr,
                uint16_t receiver_port,
                const uint8_t *data,
                uint16_t datalen)
{
  int rssi = (int)(int16_t)packetbuf_attr(PACKETBUF_ATTR_RSSI);
  printf("Received: %.*s  RSSI=%d dBm\n", datalen, (char *)data, rssi);
}

PROCESS_THREAD(tag_process, ev, data)
{
  static struct etimer timer;
  static unsigned int seq = 0;
  static char msg[32];
  uip_ipaddr_t dest;
  unsigned short seed = 0;
  int i;

  PROCESS_BEGIN();

  snprintf(my_id, sizeof(my_id), "1");

  for(i = 0; my_id[i] != '\0'; i++) {
    seed = seed * 31 + my_id[i];
  }
  random_init(seed);

  simple_udp_register(&udp_conn, BEACON_PORT, NULL, BEACON_PORT, udp_rx_callback);

  etimer_set(&timer, BEACON_INTERVAL);

  while(1) {
    PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&timer));

    seq++;
    snprintf(msg, sizeof(msg), "B,%s,%u", my_id, seq);

    uip_create_linklocal_allnodes_mcast(&dest);
    simple_udp_sendto(&udp_conn, msg, strlen(msg) + 1, &dest);

    printf("Send: %s\n", msg);
    leds_toggle(LEDS_GREEN);

    etimer_set(&timer, BEACON_INTERVAL - BEACON_JITTER
                       + random_rand() % (2 * BEACON_JITTER));
  }

  PROCESS_END();
}
