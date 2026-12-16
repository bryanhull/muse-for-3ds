// Socket-pair test. No listener, network, account or SD card required.
#include <assert.h>
#include "source/setup.c"

static int imports, expect_gadget;
int muse_import(const char *json, int gadget, int persist)
{
    assert(gadget==expect_gadget && !persist);
    assert(strstr(json,gadget?"gadget-123456":"ABCDEFGHIJKLMNOP"));
    imports++;
    return 0;
}

int mbedtls_hardware_poll(void *ctx, unsigned char *out,size_t len,size_t *got)
{
    (void)ctx; (void)out; (void)len; (void)got;
    abort(); // The test supplies its own fixed key.
}

static void send_packet(setup_view *v, const char *body, int valid)
{
    int fds[2];
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,fds));
    peer=fds[0];
    assert(!nonblocking(peer));
    used=0;
    char header[120];
    int n=snprintf(header,sizeof header,"POST /setup HTTP/1.1\r\nHost: console\r\nContent-Length: %zu\r\n\r\n",strlen(body));
    assert(write(fds[1],header,n)==n);
    assert(setup_poll(v,1)==0);
    assert(write(fds[1],body,strlen(body))==(ssize_t)strlen(body));
    assert(setup_poll(v,2)==valid);
    close(fds[1]);
    assert(peer==-1);
}

int main(void)
{
    char body[BODY_MAX+1], pin[7], kind;
    int count=0;
    while (scanf(" %c %6s %12351s",&kind,pin,body)==3) {
        assert(strlen(body)>32 && strlen(pin)==6);
        expect_gadget=kind=='P';
        setup_view v={.screen=SETUP_WAIT,.option=expect_gadget?SETUP_LAN:SETUP_GADGET};
        for (int i=0;i<16;i++) key[i]=i*17;
        opened=UINT32_MAX-10;
        send_packet(&v,body,0); // Mode is authenticated.
        v.option=expect_gadget?SETUP_GADGET:SETUP_LAN;
        char c=body[31];
        body[31]=c=='0'?'1':'0';
        send_packet(&v,body,0); // Tampered.
        body[31]=c;
        send_packet(&v,"session=not-accepted",0);
        send_packet(&v,body,1);
        assert(v.screen==SETUP_CONFIRM && !strcmp(v.code,pin));
        assert(imports==count && !v.qr[0] && !key[1]);
        assert(!setup_accept(&v,0));
        assert(setup_accept(&v,0)<0 && !pending[0]);
        assert(imports==++count);
        v.screen=SETUP_WAIT;
        for (int i=0;i<16;i++) key[i]=i*17;
        opened=0;
        send_packet(&v,body,1);
        assert(setup_poll(&v,60002)<0 && !pending[0] && setup_accept(&v,0)<0);
        assert(imports==count);
    }
    assert(count==3);
    setup_view v={.screen=SETUP_WAIT};
    opened=UINT32_MAX-9;
    assert(setup_poll(&v,599990)<0 && v.screen==SETUP_MENU);
    puts("PASS Python gadget, Python LAN and Web Crypto packets decoded across split reads");
    puts("PASS wrong method, altered ciphertext and plaintext rejected");
    puts("PASS explicit approval, single use, confirmation and setup expiry");
}
