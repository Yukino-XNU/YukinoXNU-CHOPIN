#pragma once
#include <lk/wifi_runtime.h>
#include <lk/wifi_nvram.h>
#include <lk/wifi_station.h>
struct lk_wifi_probe {
    int error;unsigned stage,link,vendor,device,bar,size,sync,own,inherited,rom,power;
    unsigned dma_stage,download_stage,commands,transferred,tx,rx,boot_test;
    unsigned rx_done,rx_error,rx_bytes,rx_declared;
    lk_u32 rx_header,rx_event;
    unsigned runtime_ready,runtime_events,runtime_bytes;
    struct lk_wifi_capability capability;
    struct lk_wifi_nvram nvram;
    int nvram_error;unsigned nvram_stage,nvram_dirty,nvram_submitted;
    unsigned control_ready,device_active,control_sequence;
    unsigned scan_active,scan_sequence,scan_channels,scan_received,scan_done;
    unsigned scan_raw,scan_rejected,scan_firmware_beacons,scan_firmware_state;
    int scan_error;
    lk_u32 command_status;
    void *cancel_context;
    int (*cancelled)(void *);
    lk_u64 dma_physical;
};
struct lk_wifi_bundle;struct lk_wifi_register_io;
int yukino_wifi_download_native(const struct lk_wifi_register_io *,int (*)(void *,int),void *,const struct lk_wifi_bundle *,const void *,unsigned,struct lk_wifi_probe *);
int yukino_wifi_board_probe(struct lk_wifi_probe *,const struct lk_wifi_bundle *);
void yukino_ui_wifi(const char *);
void yukino_wifi_publish_mac(const unsigned char *);

int yukino_wifi_runtime_poll(struct lk_wifi_probe *);
int yukino_wifi_runtime_enable(struct lk_wifi_probe *,unsigned);
int yukino_wifi_runtime_scan(struct lk_wifi_probe *);
int yukino_wifi_runtime_join(struct lk_wifi_probe *,const struct lk_wifi_join *,const struct lk_wifi_bss *);
void yukino_wifi_runtime_disconnect(void);
int yukino_wifi_runtime_output(const void *,unsigned);
int yukino_wifi_runtime_tx_paused(void);
void yukino_wifi_runtime_data_counts(unsigned *,unsigned *);
int yukino_wifi_network_join_request(struct lk_wifi_join *,struct lk_wifi_bss *);
int yukino_wifi_network_disconnect_request(void);
int yukino_wifi_network_transmit(void *,unsigned,unsigned *);
void yukino_wifi_network_wait(unsigned timeout_ms);
void yukino_wifi_network_station(const struct lk_wifi_station_status *);
void yukino_wifi_network_input(const void *,unsigned);
/* BSD frontend never touches rings: its requests are serviced by the owner. */
int yukino_wifi_network_start(void *,const struct lk_wifi_probe *);
int yukino_wifi_network_request(unsigned *);
void yukino_wifi_network_complete(int,unsigned);
int yukino_wifi_network_scan_request(void);
void yukino_wifi_network_scan_channels(unsigned char out[32]);
struct lk_wifi_bss;
void yukino_wifi_network_scan_bss(const struct lk_wifi_bss *);
void yukino_wifi_network_scan_complete(int,unsigned,unsigned);
void yukino_wifi_network_stop(void);
struct lk_wifi_network_status {unsigned stage,gets,sets,last_type,media,scans,results,scan_done;int error,last_error,scan_error;
    unsigned station_phase,failed_phase,failed_command;int station_error;
    unsigned channel_ack,channel_grant,channel_firmware_status;
    unsigned tx_done,tx_status,rx_auth,rx_rejected,rx_packets,rx_reject_code,rx_address_mismatch;};
void yukino_wifi_network_status(struct lk_wifi_network_status *);
int yukino_wifi_network_selftest(void *);
int yukino_wifi_native_stop(void);
int yukino_wifi_board_stop(void);
