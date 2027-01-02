#include <inttypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "drivers/ptp_clock.h"
#include "services/time_sync/ptp_engine.h"
#include "services/time_sync/ptp_packet.h"
#include "services/time_sync/ptp_sim.h"
#include "services/time_sync/ptp_timestamp.h"

#define CHECK(c) do { if (!(c)) { \
    fprintf(stderr,"FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); exit(1); } } while (0)
#define NS(x) ((uint64_t)(x) * UINT64_C(1000000000))
static uint64_t g_max_offset_error_ns;

static void put16(uint8_t *p, uint16_t v) {
    p[0]=(uint8_t)(v>>8); p[1]=(uint8_t)v;
}
static void put32(uint8_t *p, uint32_t v) {
    p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16);
    p[2]=(uint8_t)(v>>8); p[3]=(uint8_t)v;
}
static void put48(uint8_t *p, uint64_t v) {
    p[0]=(uint8_t)(v>>40); p[1]=(uint8_t)(v>>32);
    p[2]=(uint8_t)(v>>24); p[3]=(uint8_t)(v>>16);
    p[4]=(uint8_t)(v>>8); p[5]=(uint8_t)v;
}
static void put64(uint8_t *p, int64_t v) {
    uint64_t u=(uint64_t)v;
    for(int i=7;i>=0;--i){p[i]=(uint8_t)u;u>>=8;}
}
static uint32_t rng_next(uint32_t *s) {
    *s=*s*UINT32_C(1664525)+UINT32_C(1013904223); return *s;
}
static void build_header(uint8_t *p, uint8_t type, uint16_t len,
                         uint16_t seq, const bh_ptp_port_identity_t *source) {
    memset(p,0,len);
    p[0]=type; p[1]=BH_PTP_VERSION_2;
    put16(p+2,len); p[4]=0;
    memcpy(p+20,source->clock_identity,8); put16(p+28,source->port_identity);
    put16(p+30,seq); p[32]=0;
}

static void test_packet_codec(void) {
    bh_ptp_port_identity_t master={{0x10,0,0,0,0,0,0,1},1};
    bh_ptp_port_identity_t client={{0x20,0,0,0,0,0,0,1},2};
    uint8_t sync[BH_PTP_SYNC_SIZE];
    build_header(sync,BH_PTP_MSG_SYNC,BH_PTP_SYNC_SIZE,65535,&master);
    put48(sync+34,1234); put32(sync+40,567890);
    bh_ptp_packet_t pkt;
    CHECK(bh_ptp_parse_packet(sync,sizeof(sync),0,&pkt)==BH_PTP_PARSE_OK);
    CHECK(pkt.type==BH_PTP_MSG_SYNC && pkt.sequence_id==65535 &&
          pkt.origin_timestamp.seconds==1234 &&
          pkt.origin_timestamp.nanoseconds==567890);

    uint8_t follow[BH_PTP_FOLLOW_UP_SIZE];
    build_header(follow,BH_PTP_MSG_FOLLOW_UP,BH_PTP_FOLLOW_UP_SIZE,65535,&master);
    put48(follow+34,1234); put32(follow+40,567891); put64(follow+8,-65536);
    CHECK(bh_ptp_parse_packet(follow,sizeof(follow),0,&pkt)==BH_PTP_PARSE_OK);
    CHECK(pkt.precise_origin_timestamp.nanoseconds==567891 &&
          pkt.correction_raw==-65536);

    bh_ptp_timestamp_t origin={1234,567890};
    uint8_t req[BH_PTP_DELAY_REQ_SIZE];
    CHECK(bh_ptp_build_delay_req(0,&client,7,&origin,65536,req)==BH_PTP_PARSE_OK);
    CHECK(bh_ptp_parse_packet(req,sizeof(req),0,&pkt)==BH_PTP_PARSE_OK);
    CHECK(pkt.type==BH_PTP_MSG_DELAY_REQ && pkt.sequence_id==7 &&
          pkt.correction_raw==65536);

    uint8_t resp[BH_PTP_DELAY_RESP_SIZE];
    build_header(resp,BH_PTP_MSG_DELAY_RESP,BH_PTP_DELAY_RESP_SIZE,7,&master);
    put48(resp+34,1235); put32(resp+40,1);
    memcpy(resp+44,client.clock_identity,8); put16(resp+52,client.port_identity);
    CHECK(bh_ptp_parse_packet(resp,sizeof(resp),0,&pkt)==BH_PTP_PARSE_OK);
    CHECK(pkt.requesting_port.port_identity==2 &&
          pkt.receive_timestamp.seconds==1235);

    uint8_t announce[BH_PTP_ANNOUNCE_SIZE];
    build_header(announce,BH_PTP_MSG_ANNOUNCE,BH_PTP_ANNOUNCE_SIZE,3,&master);
    put48(announce+34,2000); put32(announce+40,4);
    announce[47]=128; announce[48]=6; announce[49]=33;
    put16(announce+50,250);
    announce[52]=127;
    memcpy(announce+53,master.clock_identity,8);
    put16(announce+61,2); announce[63]=0x20;
    CHECK(bh_ptp_parse_packet(announce,sizeof(announce),0,&pkt)==BH_PTP_PARSE_OK);
    CHECK(pkt.grandmaster_priority1==128 && pkt.grandmaster_class==6 &&
          pkt.steps_removed==2 && pkt.time_source==0x20);

    CHECK(bh_ptp_parse_packet(NULL,44,0,&pkt)==BH_PTP_ERR_NULL);
    CHECK(bh_ptp_parse_packet(sync,43,0,&pkt)==BH_PTP_ERR_LENGTH);
    sync[1]=3;
    CHECK(bh_ptp_parse_packet(sync,sizeof(sync),0,&pkt)==BH_PTP_ERR_VERSION);
    sync[1]=2; put16(sync+2,43);
    CHECK(bh_ptp_parse_packet(sync,sizeof(sync),0,&pkt)==BH_PTP_ERR_LENGTH);
}

static void test_fixed_point(void) {
    int64_t ns;
    CHECK(bh_ptp_ts_to_ns(123,456,&ns) && ns==123000000456LL);
    CHECK(bh_ptp_correction_to_ns(65536,&ns) && ns==1);
    CHECK(bh_ptp_correction_to_ns(-65536,&ns) && ns==-1);
    bh_ptp_offset_delay_t od;
    CHECK(bh_ptp_compute_offset_delay(1000000000,1100000000,1200000000,1300000000,
                                      0,0,&od)==BH_PTP_ARITH_OK);
    CHECK(od.path_delay_ns==100000000 && od.offset_ns==0);
}

static void test_malformed_fuzz(void) {
    uint32_t seed=0x534f4141u;
    bh_ptp_packet_t pkt;
    uint8_t buf[96];
    for(uint32_t i=0;i<100000;++i) {
        uint32_t len=rng_next(&seed)%97u;
        for(uint32_t j=0;j<len;++j) buf[j]=(uint8_t)rng_next(&seed);
        (void)bh_ptp_parse_packet(buf,len,(uint8_t)(rng_next(&seed)&7u),&pkt);
    }
    uint8_t one[44]={0};
    for(uint32_t i=0;i<10000;++i) {
        uint32_t val=rng_next(&seed);
        memset(one,0,sizeof(one));
        one[0]=(uint8_t)(val&0xfu); one[1]=2;
        put16(one+2,44); one[4]=(uint8_t)(val>>8);
        put16(one+30,(uint16_t)val);
        (void)bh_ptp_parse_packet(one,sizeof(one),one[4],&pkt);
    }
}

static void test_randomized_samples(void) {
    uint32_t seed=0x50545031u;
    g_max_offset_error_ns=0u;
    bh_ptp_engine_config_t cfg=bh_ptp_engine_default_config();
    bh_ptp_engine_t e;
    CHECK(bh_ptp_engine_init(&e,&cfg));
    bh_ptp_port_identity_t master={{0x70,0,0,0,0,0,0,1},1};
    bh_ptp_port_identity_t client={{0x80,0,0,0,0,0,0,1},1};
    for(uint32_t i=0;i<10000;++i) {
        uint16_t seq=(uint16_t)i;
        int64_t true_offset=(int64_t)(rng_next(&seed)%2000001u)-1000000LL;
        uint64_t master_ns=NS(1000000+i);
        uint64_t forward=300000+(rng_next(&seed)%100000u);
        uint64_t reverse=300000+(rng_next(&seed)%100000u);
        int64_t client_sync=(int64_t)master_ns+true_offset+(int64_t)forward;
        int64_t client_req=(int64_t)master_ns+true_offset+(int64_t)500000;
        int64_t master_rx=(int64_t)master_ns+(int64_t)500000+(int64_t)reverse;

        uint8_t sync[BH_PTP_SYNC_SIZE];
        build_header(sync,BH_PTP_MSG_SYNC,BH_PTP_SYNC_SIZE,seq,&master);
        put48(sync+34,master_ns/1000000000ULL);
        put32(sync+40,(uint32_t)(master_ns%1000000000ULL));
        bh_ptp_engine_feed(&e,(uint64_t)client_sync,sync,sizeof(sync));

        uint8_t follow[BH_PTP_FOLLOW_UP_SIZE];
        build_header(follow,BH_PTP_MSG_FOLLOW_UP,BH_PTP_FOLLOW_UP_SIZE,seq,&master);
        put48(follow+34,master_ns/1000000000ULL);
        put32(follow+40,(uint32_t)(master_ns%1000000000ULL));
        bh_ptp_engine_feed(&e,(uint64_t)client_sync,follow,sizeof(follow));

        uint8_t req[BH_PTP_DELAY_REQ_SIZE];
        bh_ptp_timestamp_t origin={(uint64_t)client_req/1000000000ULL,
                                   (uint32_t)((uint64_t)client_req%1000000000ULL)};
        CHECK(bh_ptp_build_delay_req(0,&client,seq,&origin,0,req)==BH_PTP_PARSE_OK);
        bh_ptp_engine_feed(&e,(uint64_t)client_req,req,sizeof(req));

        uint8_t resp[BH_PTP_DELAY_RESP_SIZE];
        build_header(resp,BH_PTP_MSG_DELAY_RESP,BH_PTP_DELAY_RESP_SIZE,seq,&master);
        put48(resp+34,(uint64_t)master_rx/1000000000ULL);
        put32(resp+40,(uint32_t)((uint64_t)master_rx%1000000000ULL));
        memcpy(resp+44,client.clock_identity,8); put16(resp+52,client.port_identity);
        bh_ptp_engine_feed(&e,(uint64_t)client_req+reverse,resp,sizeof(resp));
        bh_ptp_sample_t candidate;
        if(bh_ptp_engine_get_candidate(&e,(uint64_t)client_req+reverse,&candidate)) {
            int64_t err=candidate.offset_ns-true_offset;
            uint64_t mag=err<0?(uint64_t)(-(err+1))+1u:(uint64_t)err;
            if(mag>g_max_offset_error_ns) g_max_offset_error_ns=mag;
        }
    }
    CHECK(e.accepted_samples>9000u);
    bh_ptp_report_t report;
    bh_ptp_engine_report(&e,NS(1000000+10000),&report);
    CHECK(report.have_offset);
}

static void test_hardware_contract(void) {
    bh_ptp_clock_set_backend(NULL);
    bh_ptp_clock_timestamp_t ts={1,2,3};
    CHECK(bh_ptp_clock_get_time(&ts)==BH_PTP_CLOCK_UNSUPPORTED);
    CHECK(ts.seconds==0 && ts.nanoseconds==0);
    CHECK(ptp_clock_get_time(&ts)==-1);
    bh_ptp_clock_sim_init(1234,567,25);
    CHECK(bh_ptp_clock_get_time(&ts)==BH_PTP_CLOCK_AVAILABLE);
    CHECK(ts.seconds==1234 && ts.nanoseconds==567 && ts.uncertainty_ns==25);
    bh_ptp_clock_capabilities_t caps;
    CHECK(bh_ptp_clock_discover(&caps)==BH_PTP_CLOCK_AVAILABLE);
    CHECK(caps.hardware_timestamping && caps.cross_timestamp);
}

static void test_follow_before_sync(void) {
    bh_ptp_engine_config_t cfg=bh_ptp_engine_default_config();
    bh_ptp_engine_t engine;
    CHECK(bh_ptp_engine_init(&engine,&cfg));
    bh_ptp_port_identity_t master={{0x70,0,0,0,0,0,0,1},1};
    bh_ptp_port_identity_t client={{0x80,0,0,0,0,0,0,1},1};
    uint16_t seq=42;
    uint64_t master_ns=NS(10);
    int64_t offset=5000000;
    uint64_t local_receive=(uint64_t)master_ns+(uint64_t)offset+100000;
    uint8_t follow[BH_PTP_FOLLOW_UP_SIZE];
    build_header(follow,BH_PTP_MSG_FOLLOW_UP,BH_PTP_FOLLOW_UP_SIZE,seq,&master);
    put48(follow+34,master_ns/1000000000ULL); put32(follow+40,(uint32_t)(master_ns%1000000000ULL));
    bh_ptp_engine_feed(&engine,local_receive,follow,sizeof(follow));

    uint8_t sync[BH_PTP_SYNC_SIZE];
    build_header(sync,BH_PTP_MSG_SYNC,BH_PTP_SYNC_SIZE,seq,&master);
    put48(sync+34,master_ns/1000000000ULL); put32(sync+40,(uint32_t)(master_ns%1000000000ULL));
    bh_ptp_engine_feed(&engine,local_receive,sync,sizeof(sync));

    uint64_t local_req=(uint64_t)master_ns+(uint64_t)offset+500000;
    bh_ptp_timestamp_t origin={local_req/1000000000ULL,(uint32_t)(local_req%1000000000ULL)};
    uint8_t req[BH_PTP_DELAY_REQ_SIZE];
    CHECK(bh_ptp_build_delay_req(0,&client,seq,&origin,0,req)==BH_PTP_PARSE_OK);
    bh_ptp_engine_feed(&engine,local_req,req,sizeof(req));

    uint64_t master_rx=master_ns+500000+200000;
    uint8_t resp[BH_PTP_DELAY_RESP_SIZE];
    build_header(resp,BH_PTP_MSG_DELAY_RESP,BH_PTP_DELAY_RESP_SIZE,seq,&master);
    put48(resp+34,master_rx/1000000000ULL); put32(resp+40,(uint32_t)(master_rx%1000000000ULL));
    memcpy(resp+44,client.clock_identity,8); put16(resp+52,client.port_identity);
    bh_ptp_engine_feed(&engine,local_req+200000,resp,sizeof(resp));
    CHECK(engine.accepted_samples==1u);
}

static void test_virtual_network(void) {
    bh_ptp_simnet_t sim;
    bh_ptp_engine_config_t cfg=bh_ptp_engine_default_config();
    cfg.max_path_delay_ns=NS(1);
    cfg.max_abs_offset_ns=NS(1);
    bh_ptp_engine_t engine;
    CHECK(bh_ptp_engine_init(&engine,&cfg));
    bh_ptp_simnet_init(&sim,0x12345678u,NS(100),NS(100000000));
    sim.symmetric_delay_ns=100000;
    sim.client_drift_ppb=50000;
    sim.reference_drift_ppb=-10000;
    sim.duplicate_packets=true;
    sim.follow_before_sync=true;
    sim.loss_percent=5;
    for(uint32_t i=0;i<2000;++i)
        bh_ptp_simnet_tick(&sim,&engine,NS(100)+(uint64_t)i*NS(1)/10);
    bh_ptp_report_t report;
    bh_ptp_engine_report(&engine,NS(300),&report);
    CHECK(report.state==BH_PTP_STATE_ACCEPTED ||
          report.state==BH_PTP_STATE_HOLDOVER ||
          report.state==BH_PTP_STATE_EXPIRED ||
          report.state==BH_PTP_STATE_UNSYNCED);
    bh_ptp_simnet_fail_reference(&sim);
    bh_ptp_engine_report(&engine,NS(301),&report);
    bh_ptp_simnet_reset_reference(&sim);
    bh_ptp_simnet_jump_client(&sim,1000000);
}

int main(void) {
    test_packet_codec();
    test_fixed_point();
    test_malformed_fuzz();
    test_randomized_samples();
    test_hardware_contract();
    test_follow_before_sync();
    test_virtual_network();
    printf("PTP memory: engine=%zu bytes, sync_pending=%zu bytes, delay_pending=%zu bytes, simnet=%zu bytes\n",
           sizeof(bh_ptp_engine_t),sizeof(bh_ptp_sync_pending_t),
           sizeof(bh_ptp_delay_pending_t),sizeof(bh_ptp_simnet_t));
    printf("PTP synthetic offset max_error_ns=%" PRIu64 "\n",
           g_max_offset_error_ns);
    puts("test_ptp_003a: all checks passed");
    return 0;
}
