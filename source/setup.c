// Only listens during an explicit setup window. The trusted companion sends
// ciphertext, never downloads executable code from this HTTP endpoint.
#include "setup.h"
#include "envelope.h"
#include "muse_link.h"
#include "platform.h"
#include "mbedtls/platform_util.h"
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define PORT 8080
#define HEAD_MAX 4096
#define BODY_MAX (7+2*(SETUP_MAX+28))
static int server=-1, peer=-1;
static char request[HEAD_MAX+BODY_MAX+1], pending[SETUP_MAX+1];
static size_t used;
static uint32_t opened, received;
static uint8_t key[16];

static void drop(int *fd)
{
    if (*fd>=0) close(*fd);
    *fd=-1;
}

static void stop_listening(setup_view *v)
{
    drop(&peer);
    drop(&server);
    used=0;
    mbedtls_platform_zeroize(request,sizeof request);
    mbedtls_platform_zeroize(key,sizeof key);
    mbedtls_platform_zeroize(v->qr,sizeof v->qr);
}

void setup_stop(setup_view *v)
{
    stop_listening(v);
    mbedtls_platform_zeroize(pending,sizeof pending);
    int option=v->option;
    memset(v,0,sizeof *v);
    v->option=option;
}

static int nonblocking(int fd)
{
    int flags=fcntl(fd,F_GETFL,0);
    return flags<0 ? -1 : fcntl(fd,F_SETFL,flags|O_NONBLOCK);
}

// UDP connect chooses the interface without sending a packet.
static int local_address(struct sockaddr_in *addr)
{
    int fd=socket(AF_INET,SOCK_DGRAM,0);
    if (fd<0) return -1;
    addr->sin_family=AF_INET;
    addr->sin_port=htons(PORT);
    addr->sin_addr.s_addr=inet_addr("192.168.0.1");
    socklen_t len=sizeof *addr;
    int rc=connect(fd,(struct sockaddr *)addr,sizeof *addr);
    if (!rc) rc=getsockname(fd,(struct sockaddr *)addr,&len);
    close(fd);
    if (rc) return -1;
    unsigned ip=ntohl(addr->sin_addr.s_addr);
    return (ip>>24)==10 || (ip>>20)==0xac1 || (ip>>16)==0xc0a8 ? 0 : -1;
}

int setup_start(setup_view *v, uint32_t now)
{
    setup_stop(v);
    struct sockaddr_in addr={0};
    size_t got=0;
    if (v->option==SETUP_SD || local_address(&addr)) return -1;
    server=socket(AF_INET,SOCK_STREAM,0);
    if (server<0) return -1;
    int one=1;
    setsockopt(server,SOL_SOCKET,SO_REUSEADDR,&one,sizeof one);
    addr.sin_port=htons(PORT);
    if (nonblocking(server)<0 || bind(server,(struct sockaddr *)&addr,sizeof addr) ||
        listen(server,2) || mbedtls_hardware_poll(NULL,key,sizeof key,&got) || got!=sizeof key) {
        setup_stop(v);
        return -1;
    }
    snprintf(v->ip,sizeof v->ip,"%s",inet_ntoa(addr.sin_addr));
    int pos=snprintf(v->qr,sizeof v->qr,"M3:%c:%s:",v->option==SETUP_GADGET?'P':'L',v->ip);
    for (unsigned i=0; i<sizeof key; ++i)
        snprintf(v->qr+pos+2*i,3,"%02X",key[i]);
    opened=now;
    v->seconds=600;
    v->screen=SETUP_WAIT;
    return 0;
}

// One bounded form POST per connection. Reject duplicate lengths and chunking.
static int receive_packet(setup_view *v)
{
    int n=recv(peer,request+used,sizeof request-1-used,0);
    if (n<0 && (errno==EAGAIN || errno==EWOULDBLOCK)) return 0;
    if (n<=0 || memchr(request+used,0,n)) return -1;
    used+=(size_t)n;
    request[used]=0;
    char *end=strstr(request,"\r\n\r\n");
    if (!end) return used>=HEAD_MAX ? -1 : 0;
    size_t head=(size_t)(end-request)+4;
    static const char first[]="POST /setup HTTP/1.1\r\n";
    if (head>HEAD_MAX || strncmp(request,first,sizeof first-1)) return -1;
    size_t len=0;
    for (char *p=request+sizeof first-1; p<end;) {
        char *line=strstr(p,"\r\n");
        if (!line || !strncasecmp(p,"Transfer-Encoding:",18)) return -1;
        if (!strncasecmp(p,"Content-Length:",15)) {
            p+=15;
            while (*p==' ') ++p;
            if (len || p>=line || line-p>5 || strspn(p,"0123456789")!=(size_t)(line-p)) return -1;
            len=(size_t)strtoul(p,NULL,10);
            if (!len || len>BODY_MAX) return -1;
        }
        p=line+2;
    }
    if (!len || used>head+len) return -1;
    if (used<head+len) return 0;
    if (setup_open(request+head,len,key,v->option==SETUP_GADGET,pending,v->code)) return -1;
    const char reply[]="HTTP/1.1 204 No Content\r\nConnection: close\r\nCache-Control: no-store\r\n\r\n";
    send(peer,reply,sizeof reply-1,0);
    return 1;
}

int setup_poll(setup_view *v, uint32_t now)
{
    if (v->screen!=SETUP_WAIT && v->screen!=SETUP_CONFIRM) return 0;
    unsigned limit=v->screen==SETUP_CONFIRM ? 60 : 600;
    unsigned elapsed=(now-opened)/1000;
    if (elapsed>=limit) { setup_stop(v); return -1; }
    v->seconds=limit-elapsed;
    if (v->screen==SETUP_CONFIRM) return 0;
    if (peer<0) {
        struct sockaddr_in remote={0};
        socklen_t size=sizeof remote;
        peer=accept(server,(struct sockaddr *)&remote,&size);
        if (peer<0) {
            if (errno==EWOULDBLOCK || errno==EAGAIN || errno==EINTR) return 0;
            setup_stop(v);
            return -1;
        }
        if (nonblocking(peer)<0) { drop(&peer); return 0; }
        received=now;
        used=0;
    }
    int rc=(now-received>=5000) ? -1 : receive_packet(v);
    if (rc<0) drop(&peer);
    if (rc!=1) return 0;
    stop_listening(v);
    v->screen=SETUP_CONFIRM;
    v->seconds=60;
    opened=now;
    return 1;
}

int setup_accept(setup_view *v, int remember)
{
    if (v->screen!=SETUP_CONFIRM || !pending[0]) return -1;
    int rc=muse_import(pending,v->option==SETUP_GADGET,remember);
    setup_stop(v);
    return rc;
}
