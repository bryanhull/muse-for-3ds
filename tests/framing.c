// Standalone smoke tests for ordinary WebSocket frame boundaries.
// Local byte strings only. No sockets or TLS session.
#include "source/ws.c"
static unsigned now;
static const unsigned char *input;
static size_t remaining;
uint32_t net_now_ms(void) {return now++;}
int mbedtls_hardware_poll(void *ctx,unsigned char *out,size_t len,size_t *olen) {
    (void)ctx; if (len==16) memcpy(out,"the sample nonce",16); else memset(out,0,len); *olen=len; return 0;
}
int tls_write_all(tls_t *t,const void *buf,size_t n,int ms) {
    (void)t; (void)buf; (void)ms; return (int)n;
}
int tls_read_some(tls_t *t,void *buf,size_t n,int ms) {
    (void)t;
    if(!remaining) {now+=ms; return 0;}
    if(n>remaining) n=remaining;
    memcpy(buf,input,n); input+=n; remaining-=n;
    return (int)n;
}
static void supply(const unsigned char *p,size_t n) {input=p; remaining=n;}
static int failures;
static void check(const char *name,int ok) {
    printf("%s %s\n",ok?"PASS":"FAIL",name);
    if(!ok) failures++;
}
#define HEAD "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: s3pPLMBiTxaQ9kYGzzhZRbK+xOo=\r\n\r\n"
int main(void) {
    const unsigned char both[]=HEAD "\x82\x02OK";
    const size_t head=sizeof(HEAD)-1;
    uint8_t buf[8]={0};
    ws_t ws={0};
    supply(both,head);
    check("normal header accepted",ws_connect(&ws,NULL,"example.invalid","/",NULL,1000)==0);
    supply(both+head,3);
    check("partial frame survives poll timeout",ws_recv(&ws,buf,sizeof(buf),16)==0 && ws.rx_len==3);
    supply(both+head+3,1);
    check("resumed frame delivered once",ws_recv(&ws,buf,sizeof(buf),16)==2 && !memcmp(buf,"OK",2));
    ws_free(&ws);
    supply(both,sizeof(both)-1);
    int rc=ws_connect(&ws,NULL,"example.invalid","/",NULL,1000);
    printf("  early frame first byte = 0x%02x (expected 0x82)\n",ws.rx_len?ws.rx[0]:0);
    check("combined header and first frame preserves payload",rc==0 && ws_recv(&ws,buf,sizeof(buf),16)==2 && !memcmp(buf,"OK",2));
    ws_free(&ws);
    static const unsigned char refused[]="HTTP/1.1 503 Service Unavailable\r\nContent-Length: 0\r\n\r\n";
    supply(refused,sizeof(refused)-1);
    rc=ws_connect(&ws,NULL,"example.invalid","/",NULL,1000);
    check("refusal reported",rc==503);
    printf("  allocated RX buffer after refusal = %u bytes\n",ws.rx?(unsigned)WS_RX_CAP:0);
    check("failed upgrade leaves no RX allocation with caller",!ws.rx);
    ws_free(&ws);
    return failures?1:0;
}
