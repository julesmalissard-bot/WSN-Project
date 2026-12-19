/*
 * anchor_mqtt.c : Fixed anchor of the RSSI tracking system (MQTT version)
 *
 * Based on the Lab 4 mqtt-client.c: the Si7021 sensor part is replaced by
 * the reception of beacons coming from the mobile tag.
 *
 *   Mobile tag --(UDP beacon, 1 hop)--> Anchor --(RPL/6LoWPAN)--> Border Router
 *        --(SLIP/tun0)--> Mosquitto broker (PC)
 *
 *   Listens  : UDP port 8766, beacons "B,<tag_id>,<seq>"
 *   Publishes: raspberry/cookie/rssi
 *              {"a":<anchor>,"t":<tag>,"seq":<seq>,"rssi":<dBm>,"uptime":<s>}
 *
 * The code has two cooperating parts:
 *   A) beacon_rx_callback(): receives a beacon, measures its RSSI and stores
 *      it in a small queue.
 *   B) the MQTT state machine (same as Lab 4): connects to the broker and
 *      publishes the queued measurements.
 *
 * project-conf.h: same as Lab 4 (broker "fd00::1", org id "cookienode", ...)
 */

#include "contiki.h"
#include "net/routing/routing.h"
#include "mqtt.h"
#include "net/ipv6/uip.h"
#include "net/ipv6/uip-ds6.h"
#include "net/ipv6/simple-udp.h"
#include "net/ipv6/uiplib.h"
#include "net/packetbuf.h"
#include "net/linkaddr.h"
#include "sys/etimer.h"
#include "sys/ctimer.h"
#include "dev/leds.h"
#include "os/sys/log.h"
#include <string.h>
#include <strings.h>
#include <stdio.h>
#include <stdlib.h>

/*---------------------------------------------------------------------------*/
#define LOG_MODULE "anchor"
#define LOG_LEVEL LOG_LEVEL_DBG

/*---------------------------------------------------------------------------*/
/* Settings that can be overridden from project-conf.h */
#ifdef MQTT_CLIENT_CONF_BROKER_IP_ADDR
#define MQTT_CLIENT_BROKER_IP_ADDR MQTT_CLIENT_CONF_BROKER_IP_ADDR
#else
#define MQTT_CLIENT_BROKER_IP_ADDR "fd00::1"      /* PC address on tun0 */
#endif

#ifdef MQTT_CLIENT_CONF_ORG_ID
#define MQTT_CLIENT_ORG_ID MQTT_CLIENT_CONF_ORG_ID
#else
#define MQTT_CLIENT_ORG_ID "cookienode"
#endif

#ifdef MQTT_CLIENT_CONF_AUTH_TOKEN
#define MQTT_CLIENT_AUTH_TOKEN MQTT_CLIENT_CONF_AUTH_TOKEN
#else
#define MQTT_CLIENT_AUTH_TOKEN "AUTHTOKEN"
#endif

#ifdef MQTT_CLIENT_CONF_USERNAME
#define MQTT_CLIENT_USERNAME MQTT_CLIENT_CONF_USERNAME
#else
#define MQTT_CLIENT_USERNAME "mqtt-cookie"
#endif

#define MQTT_CLIENT_STATUS_LED LEDS_RED  /* connection / publish feedback */

/*---------------------------------------------------------------------------*/
/* Anchor settings */
#define ANCHOR_ID            1                       /* change per anchor */
#define BEACON_PORT          8766                    /* UDP port for beacons */
#define LAB_PUB_TOPIC        "raspberry/cookie/rssi" /* anchor -> broker */

#define BEACON_QUEUE_LEN     4      /* beacons waiting to be published */
#define PUBLISH_CHECK_PERIOD (CLOCK_SECOND >> 2)  /* check the queue every 0.25 s */

/*---------------------------------------------------------------------------*/
/* Timing */
#define STATE_MACHINE_PERIODIC   (CLOCK_SECOND >> 1)
#define CONNECTING_LED_DURATION  (CLOCK_SECOND >> 2)
#define PUBLISH_LED_ON_DURATION  (CLOCK_SECOND >> 3)
#define NET_CONNECT_PERIODIC     (CLOCK_SECOND >> 2)
#define NO_NET_LED_DURATION      (NET_CONNECT_PERIODIC >> 1)

/* Connections and reconnections */
#define RETRY_FOREVER            0xFF
#define RECONNECT_INTERVAL       (CLOCK_SECOND * 2)
#define RECONNECT_ATTEMPTS       RETRY_FOREVER
#define CONNECTION_STABLE_TIME   (CLOCK_SECOND * 5)
static struct timer connection_life; /* connection considered stable after 5 s */
static uint8_t connect_attempt;

/* State machine states */
static uint8_t state;
#define STATE_INIT           0 /* register the MQTT connection            */
#define STATE_REGISTERED     1 /* waiting for a global IPv6 address (RPL) */
#define STATE_CONNECTING     2 /* TCP/MQTT connection in progress         */
#define STATE_CONNECTED      3 /* MQTT connection established             */
#define STATE_PUBLISHING     4  /* normal operation: publish measurements  */
#define STATE_DISCONNECTED   5 /* connection lost: retry                  */
#define STATE_CONFIG_ERROR   0xFE
#define STATE_ERROR          0xFF

/*---------------------------------------------------------------------------*/
#define DEFAULT_TYPE_ID            "mqtt-client"
#define DEFAULT_BROKER_PORT        1883
#define DEFAULT_KEEP_ALIVE_TIMER   60

#define CONFIG_ORG_ID_LEN          32
#define CONFIG_TYPE_ID_LEN         32
#define CONFIG_AUTH_TOKEN_LEN      32
#define CONFIG_IP_ADDR_STR_LEN     64

#define QUICKSTART "quickstart"

/*---------------------------------------------------------------------------*/
PROCESS_NAME(mqtt_client_process);
AUTOSTART_PROCESSES(&mqtt_client_process);

typedef struct mqtt_client_config {
  char org_id[CONFIG_ORG_ID_LEN];
  char type_id[CONFIG_TYPE_ID_LEN];
  char auth_token[CONFIG_AUTH_TOKEN_LEN];
  char broker_ip[CONFIG_IP_ADDR_STR_LEN];
  uint16_t broker_port;
} mqtt_client_config_t;

/*---------------------------------------------------------------------------*/
#define MAX_TCP_SEGMENT_SIZE 32
#define BUFFER_SIZE          64
#define APP_BUFFER_SIZE      128

static char client_id[BUFFER_SIZE]; /* MQTT client id (unique per node)  */
static char pub_topic[BUFFER_SIZE];  /* topic on which we publish         */

static struct mqtt_connection conn;  /* the MQTT connection               */
static char app_buffer[APP_BUFFER_SIZE]; /* JSON message being published */
static struct etimer publish_periodic_timer;  /* drives the state machine */
static struct ctimer ct;   /* turns the status LED off          */
static const char *broker_ip = MQTT_CLIENT_BROKER_IP_ADDR;
static mqtt_client_config_t conf;

static struct simple_udp_connection beacon_conn; /* UDP socket for beacons */

/* Queue of beacons received by UDP and waiting to be published.
 * It is a circular buffer: q_head is the oldest entry, q_count how many
 * entries are waiting. */
struct beacon_report {
  unsigned int tag_id;  /* which tag sent the beacon       */
  unsigned int seq;  /* its sequence number             */
  int rssi; /* RSSI measured on reception, dBm */
};
static struct beacon_report beacon_queue[BEACON_QUEUE_LEN];
static uint8_t q_head = 0;    /* next entry to publish */
static uint8_t q_count = 0;   /* entries waiting       */

PROCESS(mqtt_client_process, "Anchor MQTT Client");

/*---------------------------------------------------------------------------*/
static void
publish_led_off(void *d)
{
  leds_off(MQTT_CLIENT_STATUS_LED);
}
/*---------------------------------------------------------------------------*/
/* Read the RSSI (dBm) of the last received frame */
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
/* UDP callback: a beacon from the mobile tag has been received */
static void
beacon_rx_callback(struct simple_udp_connection *c,
                   const uip_ipaddr_t *source_addr,
                   uint16_t source_port,
                   const uip_ipaddr_t *dest_addr,
                   uint16_t dest_port,
                   const uint8_t *data, uint16_t datalen)
{
  char buf[32];
  unsigned int tag_id = 0, seq = 0;
  int rssi;
  uint8_t tail;

  /* Read the RSSI first: the packetbuf may be overwritten later */
  rssi = get_last_rssi();

  /* UDP payloads are not null-terminated: copy and terminate */
  if(datalen >= sizeof(buf)) {
    datalen = sizeof(buf) - 1;
  }
  memcpy(buf, data, datalen);
  buf[datalen] = '\0';

  /* parse "B,<tag>,<seq>" without sscanf (sscanf needs libc system calls) */
  if(strncmp(buf, "B,", 2) != 0) {
    printf("Invalid beacon: %s\n", buf);
    return;
  }
  {
    char *comma = strchr(buf + 2, ',');
    if(comma == NULL) {
      printf("Invalid beacon: %s\n", buf);
      return;
    }
    tag_id = (unsigned int)atoi(buf + 2);
    seq = (unsigned int)atoi(comma + 1);
  }

  /* Serial output: useful for the RSSI calibration at known distances */
  printf("Beacon tag=%u seq=%u RSSI=%d dBm\n", tag_id, seq, rssi);

  if(q_count >= BEACON_QUEUE_LEN) {
    printf("Queue full, beacon dropped\n");
    return;
  }
  tail = (q_head + q_count) % BEACON_QUEUE_LEN;
  beacon_queue[tail].tag_id = tag_id;
  beacon_queue[tail].seq = seq;
  beacon_queue[tail].rssi = rssi;
  q_count++;

  /* Wake the MQTT process, but only once connected: calling the state
   * machine in other states would restart the connection procedure. */
  if(state == STATE_PUBLISHING) {
    process_poll(&mqtt_client_process);
  }
}
/*---------------------------------------------------------------------------*/
static void
mqtt_event(struct mqtt_connection *m, mqtt_event_t event, void *data)
{
  switch(event) {
  case MQTT_EVENT_CONNECTED: {
    LOG_DBG("Application has a MQTT connection\n");
    timer_set(&connection_life, CONNECTION_STABLE_TIME);
    state = STATE_CONNECTED;
    break;
  }
  case MQTT_EVENT_DISCONNECTED: {
    LOG_DBG("MQTT Disconnect. Reason %u\n", *((mqtt_event_t *)data));
    state = STATE_DISCONNECTED;
    process_poll(&mqtt_client_process);
    break;
  }
  case MQTT_EVENT_PUBACK: {
    LOG_DBG("Publishing complete.\n");
    break;
  }
  default:
    LOG_DBG("Application got a unhandled MQTT event: %i\n", event);
    break;
  }
}
/*---------------------------------------------------------------------------*/
static int
construct_pub_topic(void)
{
  int len = snprintf(pub_topic, BUFFER_SIZE, "%s", LAB_PUB_TOPIC);

  if(len < 0 || len >= BUFFER_SIZE) {
    LOG_INFO("Pub Topic: %d, Buffer %d\n", len, BUFFER_SIZE);
    return 0;
  }
  return 1;
}
/*---------------------------------------------------------------------------*/
static int
construct_client_id(void)
{
  /* The client id must be unique per anchor: it is built from the MAC address */
  int len = snprintf(client_id, BUFFER_SIZE, "d:%s:%s:%02x%02x%02x%02x%02x%02x",
                     conf.org_id, conf.type_id,
                     linkaddr_node_addr.u8[0], linkaddr_node_addr.u8[1],
                     linkaddr_node_addr.u8[2], linkaddr_node_addr.u8[5],
                     linkaddr_node_addr.u8[6], linkaddr_node_addr.u8[7]);

  if(len < 0 || len >= BUFFER_SIZE) {
    LOG_ERR("Client ID: %d, Buffer %d\n", len, BUFFER_SIZE);
    return 0;
  }
  return 1;
}
/*---------------------------------------------------------------------------*/
static void
update_config(void)
{
  if(construct_client_id() == 0 || construct_pub_topic() == 0) {
    state = STATE_CONFIG_ERROR;
    return;
  }

  state = STATE_INIT;
  etimer_set(&publish_periodic_timer, 0);   /* run the state machine ASAP */
}
/*---------------------------------------------------------------------------*/
static int
init_config(void)
{
  memset(&conf, 0, sizeof(mqtt_client_config_t));
  memcpy(conf.org_id, MQTT_CLIENT_ORG_ID, strlen(MQTT_CLIENT_ORG_ID));
  memcpy(conf.type_id, DEFAULT_TYPE_ID, strlen(DEFAULT_TYPE_ID));
  memcpy(conf.auth_token, MQTT_CLIENT_AUTH_TOKEN, strlen(MQTT_CLIENT_AUTH_TOKEN));
  memcpy(conf.broker_ip, broker_ip, strlen(broker_ip));
  conf.broker_port = DEFAULT_BROKER_PORT;
  return 1;
}
/*---------------------------------------------------------------------------*/
/* Publish the oldest queued beacon as a JSON message */
static void
publish_next_beacon(void)
{
  struct beacon_report *b = &beacon_queue[q_head];
  int len;

  len = snprintf(app_buffer, APP_BUFFER_SIZE,
                 "{\"a\":%d,\"t\":%u,\"seq\":%u,\"rssi\":%d,\"uptime\":%lu}",
                 ANCHOR_ID, b->tag_id, b->seq, b->rssi,
                 (unsigned long)clock_seconds());

  /* Remove the entry from the queue in any case */
  q_head = (q_head + 1) % BEACON_QUEUE_LEN;
  q_count--;

  if(len < 0 || len >= APP_BUFFER_SIZE) {
    printf("Message too long (%d)\n", len);
    return;
  }

  mqtt_publish(&conn, NULL, pub_topic, (uint8_t *)app_buffer,
               strlen(app_buffer), MQTT_QOS_LEVEL_0, MQTT_RETAIN_OFF);

  leds_on(MQTT_CLIENT_STATUS_LED);
  ctimer_set(&ct, PUBLISH_LED_ON_DURATION, publish_led_off, NULL);

  printf("Published on %s: %s\n", pub_topic, app_buffer);
}
/*---------------------------------------------------------------------------*/
static void
connect_to_broker(void)
{
  mqtt_connect(&conn, conf.broker_ip, conf.broker_port, DEFAULT_KEEP_ALIVE_TIMER);
  state = STATE_CONNECTING;
}
/*---------------------------------------------------------------------------*/
static void
state_machine(void)
{
  switch(state) {
  case STATE_INIT:
    mqtt_register(&conn, &mqtt_client_process, client_id, mqtt_event,
                  MAX_TCP_SEGMENT_SIZE);

    if(strncasecmp(conf.org_id, QUICKSTART, strlen(conf.org_id)) != 0) {
      if(strlen(conf.auth_token) == 0) {
        LOG_ERR("User name set, but empty auth token\n");
        state = STATE_ERROR;
        break;
      } else {
        mqtt_set_username_password(&conn, MQTT_CLIENT_USERNAME, conf.auth_token);
      }
    }

    conn.auto_reconnect = 0;      /* we handle reconnection ourselves */
    connect_attempt = 1;
    state = STATE_REGISTERED;
    LOG_DBG("Init\n");
    /* fall through */

  case STATE_REGISTERED:
    if(uip_ds6_get_global(ADDR_PREFERRED) != NULL) {
      /* Global IPv6 address available (RPL joined): connect to the broker */
      LOG_DBG("Registered. Connect attempt %u\n", connect_attempt);
      connect_to_broker();
    } else {
      /* Still waiting for the network: blink the status LED */
      leds_on(MQTT_CLIENT_STATUS_LED);
      ctimer_set(&ct, NO_NET_LED_DURATION, publish_led_off, NULL);
    }
    etimer_set(&publish_periodic_timer, NET_CONNECT_PERIODIC);
    return;

  case STATE_CONNECTING:
    leds_on(MQTT_CLIENT_STATUS_LED);
    ctimer_set(&ct, CONNECTING_LED_DURATION, publish_led_off, NULL);
    LOG_DBG("Connecting (%u)\n", connect_attempt);
    break;

  case STATE_CONNECTED:
    /* No subscription needed for the anchor: go straight to publishing */
    state = STATE_PUBLISHING;
    /* fall through */

  case STATE_PUBLISHING:
    if(timer_expired(&connection_life)) {
      connect_attempt = 0;
    }

    /* Publish one queued beacon whenever the MQTT out buffer is free */
    if(q_count > 0 && mqtt_ready(&conn) && conn.out_buffer_sent) {
      publish_next_beacon();
    }

    /* Check again soon (also drains the queue if several beacons waited) */
    etimer_set(&publish_periodic_timer, PUBLISH_CHECK_PERIOD);
    return;

  case STATE_DISCONNECTED:
    LOG_DBG("Disconnected\n");
    if(connect_attempt < RECONNECT_ATTEMPTS || RECONNECT_ATTEMPTS == RETRY_FOREVER) {
      clock_time_t interval;
      mqtt_disconnect(&conn);
      connect_attempt++;
      interval = connect_attempt < 3 ? RECONNECT_INTERVAL << connect_attempt :
                                       RECONNECT_INTERVAL << 3;
      LOG_DBG("Disconnected. Attempt %u in %lu ticks\n", connect_attempt,
              (unsigned long)interval);
      etimer_set(&publish_periodic_timer, interval);
      state = STATE_REGISTERED;
      return;
    } else {
      state = STATE_ERROR;
      LOG_DBG("Aborting connection after %u attempts\n", connect_attempt - 1);
    }
    break;

  case STATE_CONFIG_ERROR:
    LOG_ERR("Bad configuration.\n");
    return;

  case STATE_ERROR:
  default:
    leds_on(MQTT_CLIENT_STATUS_LED);
    LOG_ERR("Default case: State=0x%02x\n", state);
    return;
  }

  /* If we did not return above, check again shortly */
  etimer_set(&publish_periodic_timer, STATE_MACHINE_PERIODIC);
}
/*---------------------------------------------------------------------------*/
PROCESS_THREAD(mqtt_client_process, ev, data)
{
  PROCESS_BEGIN();

  printf("Anchor %d MQTT client started\n", ANCHOR_ID);

  if(init_config() != 1) {
    PROCESS_EXIT();
  }

  /* Listen for beacons from the mobile tag (remote port 0 = any source port) */
  simple_udp_register(&beacon_conn, BEACON_PORT, NULL, 0, beacon_rx_callback);

  update_config();

  /* Main loop: run the state machine on timer expiry or on process_poll() */
  while(1) {
    PROCESS_YIELD();

    if((ev == PROCESS_EVENT_TIMER && data == &publish_periodic_timer) ||
       ev == PROCESS_EVENT_POLL) {
      state_machine();
    }
  }

  PROCESS_END();
}
/*---------------------------------------------------------------------------*/
