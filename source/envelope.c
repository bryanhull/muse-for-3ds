#include "envelope.h"
#include <string.h>
#include "cJSON.h"
#include "mbedtls/gcm.h"
#include "mbedtls/platform_util.h"

static int nibble(char c)
{
    if (c>='0' && c<='9') return c-'0';
    if (c>='a' && c<='f') return c-'a'+10;
    return -1;
}

int setup_open(const char *body, size_t len, const uint8_t key[16], int gadget,
               char out[SETUP_MAX+1], char code[7])
{
    static uint8_t packet[12+SETUP_MAX+16];
    mbedtls_platform_zeroize(out,SETUP_MAX+1);
    memset(code,0,7);
    if (len<=7+2*28 || len>7+2*sizeof packet || memcmp(body,"packet=",7) || (len-7)%2)
        return -1;
    size_t n=(len-7)/2;
    for (size_t i=0; i<n; ++i) {
        int a=nibble(body[7+i*2]), b=nibble(body[8+i*2]);
        if (a<0 || b<0) return -1;
        packet[i]=(uint8_t)(16*a+b);
    }
    const unsigned char *aad=(const unsigned char *)(gadget ? "M3:P" : "M3:L");
    mbedtls_gcm_context ctx;
    mbedtls_gcm_init(&ctx);
    int rc=mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,key,128);
    if (!rc)
        rc=mbedtls_gcm_auth_decrypt(&ctx,n-28,packet,12,aad,4,packet+n-16,16,
                                    packet+12,(unsigned char *)out);
    mbedtls_gcm_free(&ctx);
    // The companion emits a flat object of printable, unescaped ASCII values.
    // Reject nested input, escapes and embedded NULs before parsing.
    if (!rc) {
        size_t size=n-28;
        if (size<2 || out[0]!='{' || out[size-1]!='}') rc=-1;
        for (size_t i=1; i+1<size; ++i)
            if (out[i]<32 || out[i]>126 || strchr("{}[]\\",out[i])) rc=-1;
    }
    if (!rc) {
        cJSON *root=cJSON_ParseWithOpts(out,NULL,1);
        const char *pin=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(root,"code"));
        if (pin && strlen(pin)==6 && strspn(pin,"0123456789")==6)
            memcpy(code,pin,7);
        else rc=-1;
        cJSON_Delete(root);
    }
    if (rc) mbedtls_platform_zeroize(out,SETUP_MAX+1);
    return rc;
}
