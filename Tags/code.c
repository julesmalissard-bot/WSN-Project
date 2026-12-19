/*
 * tag.c : Mobile tag of the RSSI tracking system
 *
 * Role:
 *  - Sends a small UDP beacon every ~2 s to all nodes within one radio hop
 *  - The anchors measure the RSSI of these beacons and publish it over MQTT
 *  - The tag itself does not measure anything for the tracking; it only
 *    prints the beacons it receives from other tags (useful for debugging)
 *
 * Beacon format: "B,<tag_id>,<seq>"   e.g. "B,1,12"
 *   tag_id : identifier of this tag (must be different on each tag)
 *   seq    : counter incremented at each beacon (lets us detect lost packets)
 *
 * IMPORTANT: the anchor parses messages starting with "B,". If you change
 * the format here, change the parsing in anchor_mqtt.c as well.
 */

#include "contiki.h"
#include <stdio.h>
#include <string.h>
#include "dev/leds.h"
#include "net/ipv6/simple-udp.h"
#include "net/ipv6/uip.h"
#include "net/packetbuf.h"
#include "lib/random.h"

/* UDP port used for the beacons (same value as BEACON_PORT in the anchor) */
#define BEACON_PORT     8766

/* Time between two beacons: 2 s on average, +/- 0.25 s of random jitter.
 * The jitter avoids that several tags always transmit at the same instant
 * (which would cause radio collisions and lost beacons). */

#define BEACON_INTERVAL (2 * CLOCK_SECOND)
#define BEACON_JITTER   (CLOCK_SECOND / 4)

static struct simple_udp_connection udp_conn; /* UDP socket of the tag */
static char my_id[5]; /* own ID as text (max 4 chars) */

PROCESS(tag_process, "Tag beacon process"); 
AUTOSTART_PROCESSES(&tag_process);

/* Called each time a UDP packet arrives on BEACON_PORT, i.e. a beacon sent
 * by ANOTHER tag (a node does not receive its own transmissions).
 * It only prints the content and the RSSI on the serial line. */
static void
udp_rx_callback(struct simple_udp_connection *c,
                const uip_ipaddr_t *sender_addr,
                uint16_t sender_port,
                const uip_ipaddr_t *receiver_addr,
                uint16_t receiver_port,
                const uint8_t *data,
                uint16_t datalen)
{
/* RSSI (dBm) of the frame just received, read from the radio packet buffer.
   * Read it first thing in the callback, before anything else touches it. */
  
  int rssi = (int)(int16_t)packetbuf_attr(PACKETBUF_ATTR_RSSI);

  /* UDP payloads are not null-terminated: "%.*s" prints exactly datalen chars */
  
  printf("Received: %.*s  RSSI=%d dBm\n", datalen, (char *)data, rssi);
}

PROCESS_THREAD(tag_process, ev, data)
{
  static struct etimer timer; /* timer between two beacons              */
  static unsigned int seq = 0;  /* beacon counter                         */
  static char msg[32]; /* buffer holding the beacon text         */
  uip_ipaddr_t dest; /* destination address (multicast)        */
  unsigned short seed = 0; /* seed of the random number generator    */
  int i;

  PROCESS_BEGIN();
/* --- Tag identifier -------------------------------------------------- */
  /* CHANGE THIS VALUE for each tag you flash ("1", "2", "3", ...) */
  snprintf(my_id, sizeof(my_id), "1");

  /* --- Random generator ------------------------------------------------ */
  /* Build a seed from the ID so that two tags do not generate the same
   * sequence of random delays. */
  for(i = 0; my_id[i] != '\0'; i++) {
    seed = seed * 31 + my_id[i];
  }

  /* --- UDP socket ------------------------------------------------------ */
  /* Local port = remote port = BEACON_PORT. The callback receives the
   * beacons of other tags. */
  random_init(seed);

  simple_udp_register(&udp_conn, BEACON_PORT, NULL, BEACON_PORT, udp_rx_callback);
  
/* First beacon after BEACON_INTERVAL */
  etimer_set(&timer, BEACON_INTERVAL);

  while(1) {
    /* Sleep until the timer expires (the process uses no CPU meanwhile) */
    PROCESS_WAIT_EVENT_UNTIL(etimer_expired(&timer));
    
 /* Build the beacon "B,<id>,<seq>" */
    seq++;
    snprintf(msg, sizeof(msg), "B,%s,%u", my_id, seq);

    /* Destination: link-local "all nodes" multicast address (ff02::1).
     * Every node within ONE radio hop receives it, so the tag does not need
     * to know the anchors' addresses and does not need to join RPL. */
    uip_create_linklocal_allnodes_mcast(&dest);
    simple_udp_sendto(&udp_conn, msg, strlen(msg) + 1, &dest);

     /* strlen(msg) + 1 also sends the final '\0' */
    printf("Send: %s\n", msg);
    leds_toggle(LEDS_RED); /* blinks at each beacon sent */

     /* Next beacon: 2 s +/- 0.25 s (random jitter) */
    etimer_set(&timer, BEACON_INTERVAL - BEACON_JITTER
                       + random_rand() % (2 * BEACON_JITTER));
  }

  PROCESS_END();
}
