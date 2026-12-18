#pragma once
#include <lk/wifi_scan.h>

#define LK_WIFI_ASSOC_BYTES 592U
#define LK_WIFI_STATION_FRAME 1600U
#define LK_WIFI_RSN_MAX 256U
/* Match gen4m privacy.c allocation: BMC1 is allocated at BSS activation,
 * AP2 next. CFG_WIFI_SW_WTBL_SEARCH_FAIL skips every multiple of8, including
 * zero. These are hardware WLAN indices, not BSS0 or OwnMAC0 indices. */
#define LK_WIFI_WLAN_BMC 1U
#define LK_WIFI_WLAN_AP 2U
enum lk_wifi_station_phase {
    LK_WIFI_STA_DOWN, LK_WIFI_STA_CONFIG, LK_WIFI_STA_CHANNEL,
    LK_WIFI_STA_AUTH, LK_WIFI_STA_ASSOC, LK_WIFI_STA_KEYS,
    LK_WIFI_STA_INSTALL, LK_WIFI_STA_RUN, LK_WIFI_STA_FAILED,
    LK_WIFI_STA_DISCONNECTING
};
enum lk_wifi_station_command {
    LK_WIFI_STA_BSS, LK_WIFI_STA_PEER, LK_WIFI_STA_RX_FILTER,
    LK_WIFI_STA_CH_REQUEST, LK_WIFI_STA_CH_RELEASE,
    LK_WIFI_STA_CONNECTED, LK_WIFI_STA_PAIRWISE_KEY, LK_WIFI_STA_GROUP_KEY,
    LK_WIFI_STA_PEER_AUTH, LK_WIFI_STA_PEER_ASSOC, LK_WIFI_STA_PORT_OPEN,
    LK_WIFI_STA_PEER_REMOVE, LK_WIFI_STA_BSS_IDLE
};
struct lk_wifi_join {
    unsigned ssid_bytes,auth_upper,pmk_bytes,rsn_bytes;
    unsigned char ssid[32],bssid[6],pmk[32],rsn[LK_WIFI_RSN_MAX];
};
struct lk_wifi_station_status {
    unsigned phase,result,channel,aid,auth_upper;
    int error,rssi;
    unsigned failed_phase,failed_command;
    /* CNM: ACK 0=absent,1=accepted,2=rejected. Grant 0=absent,
     * 1=accepted,2=other BSS,3=other token,4=rejected,5=channel,
     * 6=band,7=malformed. Retained through disconnect for diagnostics. */
    unsigned channel_ack,channel_grant,channel_firmware_status;
    /* Firmware TX_DONE, distinct from host DMA consumption. Diagnostic only:
     * a successful TX status never substitutes for an AP authentication reply. */
    unsigned tx_pid,tx_done,tx_status,tx_retries,tx_rate;
    unsigned rx_packets,rx_auth,rx_address_mismatch;
    unsigned rx_management_status,rx_reject_code;
    lk_u32 rx_reject_rxd[4];
    unsigned voluntary;
    unsigned tx,rx,rejected,data_tx;
    unsigned char bssid[6],ssid[32];unsigned ssid_bytes;
};
struct lk_wifi_station;
/* One owner serializes command/TX/RX. command() means DMA submission only;
 * CMD_RESULT, channel grant, AP replies and key MICs advance the state. */
struct lk_wifi_station_io {
    void *context;
    int (*command)(void *,const struct lk_wifi_station *,unsigned,unsigned);
    int (*transmit)(void *,const void *,unsigned,int,int);
    int (*random)(void *,void *,unsigned);
    void (*status)(void *,const struct lk_wifi_station_status *);
    void (*ethernet)(void *,const void *,unsigned);
};
struct lk_wifi_station {
    struct lk_wifi_station_io io;
    struct lk_wifi_station_status status;
    struct lk_wifi_join join;
    struct lk_wifi_bss ap;
    unsigned char mac[6],snonce[32],anonce[32],ptk[64],gtk[16],rsc[8];
    unsigned char replay[8],last_m3[8];
    unsigned pending,sequence,token,config,gtk_index,keys_installed,retries,handshake;
    unsigned saved_bytes,saved_management;
    unsigned char saved[512];
    lk_u64 deadline,now,rx_pn[2][17];
};
/* The iOS16 association structure differs from desktop Airport headers. */
int lk_wifi_ios_join(const void *,unsigned,struct lk_wifi_join *);
int lk_wifi_station_ios_get(const struct lk_wifi_station_status *,unsigned,void *,unsigned,unsigned *);
/* iOS20H392 LINK_CHANGED requires32 bytes after the interface name. */
int lk_wifi_station_link_event(const struct lk_wifi_station_status *,void *,unsigned,unsigned *);
void lk_wifi_secret_clear(void *,unsigned);
int lk_wifi_station_begin(struct lk_wifi_station *,const struct lk_wifi_station_io *,
                          const unsigned char *,const struct lk_wifi_join *,const struct lk_wifi_bss *,lk_u64);
void lk_wifi_station_tick(struct lk_wifi_station *,lk_u64);
int lk_wifi_station_event(struct lk_wifi_station *,const void *,unsigned,lk_u64);
int lk_wifi_station_receive(struct lk_wifi_station *,const void *,unsigned,lk_u64);
int lk_wifi_station_output(struct lk_wifi_station *,const void *,unsigned);
void lk_wifi_station_disconnect(struct lk_wifi_station *,int);
int lk_wifi_station_command_packet(const struct lk_wifi_station *,unsigned,unsigned,void *,unsigned,unsigned *);
int lk_wifi_station_tx_packet(const void *,unsigned,int,int,void *,unsigned,unsigned *);
/* Parse an owned Connac3x RXD into its bounded raw 802.11/Ethernet payload. */
struct lk_wifi_rx_packet {const unsigned char *data;unsigned bytes,ethernet,cipher,wlan,tid,pn_valid,management_status,channel;int rssi;lk_u64 pn;};
/* RX errors: -1 bounded layout/type, -2 integrity/fragment/length,
 * -3 cipher-length or translation status on data/protected management. */
int lk_wifi_station_rx_packet(const void *,unsigned,struct lk_wifi_rx_packet *);
void lk_wifi_wpa_hmac(const void *,unsigned,const void *,unsigned,unsigned char *);
void lk_wifi_wpa_ptk(const unsigned char *,const unsigned char *,const unsigned char *,
                    const unsigned char *,const unsigned char *,unsigned char *);
int lk_wifi_wpa_unwrap(const unsigned char *,const void *,unsigned,void *,unsigned *);
