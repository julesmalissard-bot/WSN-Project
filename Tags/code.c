#include "contiki.h"

#include <stdio.h>
#include <string.h>
#include "leds.h"
#include "net/ipv6/simple-udp.h"
#include "net/ipv6/uip.h"
#include "net/packetbuf.h"
#include "lib/random.h"

#define BEACON_PORT     8766
#define BEACON_INTERVAL (2 * CLOCK_SECOND)   //2 s on average
#define BEACON_JITTER   (CLOCK_SECOND / 4)   //+- 0.25 s

static struct simple_udp_connection udp_conn;
static char my_id[5];   //own ID (max 4 characters)

/*---------------------------------------------------------------------------*/
PROCESS(tag_process, "tag process");
AUTOSTART_PROCESSES(&tag_process);

//show the beacon of another tag and its RSSI
void udp_rx_callback(struct simple_udp_connection *c,
                const uip_ipaddr_t *source_addr,
                uint16_t source_port,
                const uip_ipaddr_t *dest_addr,
                uint16_t dest_port,
                const uint8_t *data, uint16_t datalen)
{
    int16_t rssi = (int16_t)packetbuf_attr(PACKETBUF_ATTR_RSSI);
    printf("Beacon received: %s, RSSI: %d dBm\n", (char*)data, rssi);
}

/*---------------------------------------------------------------------------*/
PROCESS_THREAD(tag_process, ev, data)
{
  static struct etimer timer;
  static uint16_t seq = 0;
  static char msg[20];
  uip_ipaddr_t dest_address;
  unsigned short seed;
  int i;

  PROCESS_BEGIN();


/*---------------------------------------------------------------------------*/
  //tag ID: should be defferent numbers
  snprintf(my_id, sizeof(my_id), "1");      //write here
  snprintf(msg, sizeof(msg), "BEACON,%s,%u", my_id, seq);   //"B,..." → "BEACON,..."

/*---------------------------------------------------------------------------*/

  //seed of the random numbers = made from the ID
  seed = 0;
  for(i = 0; my_id[i] != '\0'; i++) {
    seed = seed * 31 + my_id[i];
  }
  random_init(seed);

  simple_udp_register(&udp_conn, BEACON_PORT, NULL, BEACON_PORT, udp_rx_callback);

  etimer_set(&timer, BEACON_INTERVAL - BEACON_JITTER + random_rand() % (2 * BEACON_JITTER));

  while(1) {

     PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&timer));

     //send "B,<id>,<seq>" to all nodes nearby
     seq++;
     snprintf(msg, sizeof(msg), "B,%s,%u", my_id, seq);
     uip_create_linklocal_allnodes_mcast(&dest_address);
     simple_udp_sendto(&udp_conn, msg, strlen(msg) + 1, &dest_address);
     printf("Beacon sent: %s\n", msg);

     leds_toggle(LEDS_GREEN);   //blink when sending

     //next beacon: 2 s +- 0.25 s
     etimer_set(&timer, BEACON_INTERVAL - BEACON_JITTER + random_rand() % (2 * BEACON_JITTER));
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
