#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "pc/network/p2p/natdetect.h"

static int fails = 0;
#define CHECK(cond, msg) do { if(!(cond)){ printf("FAIL: %s\n", msg); fails++; } else { printf("ok: %s\n", msg); } } while(0)

static void put16(uint8_t* p, uint16_t v){ p[0]=(uint8_t)(v>>8); p[1]=(uint8_t)v; }

/* собрать STUN Binding Response с XOR-MAPPED-ADDRESS */
static int build_stun_xor(uint8_t* buf, const uint8_t txn[12], const uint8_t ip[4], uint16_t port, bool xorIt){
    uint16_t attrType = xorIt ? 0x0020 : 0x0001;
    uint16_t mport = xorIt ? (uint16_t)(port ^ 0x2112) : port;
    uint8_t mip[4]; memcpy(mip, ip, 4);
    if (xorIt){ mip[0]^=0x21; mip[1]^=0x12; mip[2]^=0xA4; mip[3]^=0x42; }
    put16(buf+0, 0x0101); put16(buf+2, 12);
    buf[4]=0x21; buf[5]=0x12; buf[6]=0xA4; buf[7]=0x42;
    memcpy(buf+8, txn, 12);
    put16(buf+20, attrType); put16(buf+22, 8);
    buf[24]=0; buf[25]=1; put16(buf+26, mport); memcpy(buf+28, mip, 4);
    return 32;
}

int main(void){
    uint8_t txn[12] = {1,2,3,4,5,6,7,8,9,10,11,12};
    uint8_t buf[64]; char ip[64]; uint16_t port = 0;
    uint8_t rip[4] = {85,140,10,20};

    int len = build_stun_xor(buf, txn, rip, 7777, true);
    CHECK(p2p_nat_parse_stun_response(buf, len, txn, ip, sizeof(ip), &port), "stun xor parse");
    CHECK(strcmp(ip,"85.140.10.20")==0 && port==7777, "stun xor values");

    len = build_stun_xor(buf, txn, rip, 40000, false);
    CHECK(p2p_nat_parse_stun_response(buf, len, txn, ip, sizeof(ip), &port), "stun plain parse");
    CHECK(strcmp(ip,"85.140.10.20")==0 && port==40000, "stun plain values");

    uint8_t badTxn[12] = {9,9,9,9,9,9,9,9,9,9,9,9};
    CHECK(!p2p_nat_parse_stun_response(buf, len, badTxn, ip, sizeof(ip), &port), "stun bad txn rejected");
    CHECK(!p2p_nat_parse_stun_response(buf, 10, txn, ip, sizeof(ip), &port), "stun short rejected");

    /* HTTP body extract: plain */
    const char* plain = "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello";
    char body[128];
    int bl = p2p_nat_http_extract_body(plain, (int)strlen(plain), body, sizeof(body));
    CHECK(bl==5 && strcmp(body,"hello")==0, "http plain body");

    /* chunked */
    const char* chunked = "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nhello\r\n6\r\n world\r\n0\r\n\r\n";
    bl = p2p_nat_http_extract_body(chunked, (int)strlen(chunked), body, sizeof(body));
    CHECK(bl==11 && strcmp(body,"hello world")==0, "http chunked body");

    /* UPnP device XML */
    const char* xml =
      "<?xml version=\"1.0\"?>"
      "<root><device><serviceList>"
      "<service><serviceType>urn:schemas-upnp-org:service:WANPPPConnection:1</serviceType>"
      "<controlURL>/ctl/ppp</controlURL></service>"
      "<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType>"
      "<controlURL>/ctl/ip</controlURL></service>"
      "</serviceList></device></root>";
    char ctl[128];
    CHECK(p2p_nat_parse_upnp_device(xml, ctl, sizeof(ctl)), "upnp device parse");
    CHECK(strcmp(ctl,"/ctl/ip")==0, "upnp prefers WANIPConnection");

    const char* soap = "<u:GetExternalIPAddressResponse><NewExternalIPAddress> 85.140.10.20 </NewExternalIPAddress></u:GetExternalIPAddressResponse>";
    char val[64];
    CHECK(p2p_nat_xml_value(soap, "NewExternalIPAddress", val, sizeof(val)), "xml value");
    CHECK(strcmp(val,"85.140.10.20")==0, "xml value trimmed");

    printf(fails ? "FAILURES=%d\n" : "ALL OK\n", fails);
    return fails != 0;
}
