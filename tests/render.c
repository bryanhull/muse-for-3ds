#define main preview_main
#include "tools/ui_preview/preview.c"
#undef main
static int count, images;
#define C2D_DrawImageAt(...) (++count, ++images, C2D_DrawImageAt(__VA_ARGS__))
#define C2D_DrawRectangle(...) (++count, C2D_DrawRectangle(__VA_ARGS__))
#define C2D_DrawRectSolid(...) (++count, C2D_DrawRectSolid(__VA_ARGS__))
#define C2D_DrawCircleSolid(...) (++count, C2D_DrawCircleSolid(__VA_ARGS__))
#include "source/ui.c"
int main(void) {
    char data[6000] = {0};
    ui_state_t st;
    ui_init();
    for(int i=0;i<72;i++) strcat(data, "X\n");
    strcat(data,"END");
    line_index idx={0};
    index_lines(&idx,F_BODY,data,232);
    int failures=idx.count!=73 || strcmp(data+idx.offset[72],"END");
    int accents=find_glyph(F_BODY,0xE9)!=find_glyph(F_BODY,'?') &&
                find_glyph(F_HEAD,0xF1)!=find_glyph(F_HEAD,'?');
    printf("%s accented Latin letters in chat and reader\n",accents?"PASS":"FAIL");
    failures+=!accents;
    int n;
    printf("%s last line of a 73-line message remains visible\n", failures?"FAIL":"PASS");
    for(int rot=0;rot<3;rot++) {
        ui_set_rotation(rot);
        data[0]='\0';
        for(int i=0;i<300;i++) strcat(data,"answer ");
        idx.width=0;
        index_lines(&idx,F_BODY,data,(int)bubble_text_width(1));
        n=idx.count;
        int words=0;
        for(int i=0;i<idx.offset[n];i++) if(data[i]=='a') words++;
        printf("%s rotation %d shows %d/300 repeated words in %d rows\n", words==300?"PASS":"FAIL",rot,words,n);
        failures+=words!=300;
        ui_set_rotation(rot);
        begin_state(&st,MUSE_STATUS_READY,"online",1,0,1);
        memset(data,'i',4500); data[4500]=0;
        ui_history_push(1,data);
        count=images=0;
        ui_draw(&st, 3456);
        n=cached[0].count;
        printf("rotation=%d wrapped=%d calls=%d images=%d default=%d\n",rot,n,count,images,C2D_DEFAULT_MAX_OBJECTS);
        printf("%s image calls fit default object budget at rotation %d\n",images<=C2D_DEFAULT_MAX_OBJECTS?"PASS":"FAIL",rot);
        failures+=images>C2D_DEFAULT_MAX_OBJECTS;
    }
    ui_shutdown();
    return failures?1:0;
}
