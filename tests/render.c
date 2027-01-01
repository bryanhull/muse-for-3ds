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

    // settings sheet: navigation, events, forget confirmation, touch, budget
    {
        int f = 0, evs;
        ui_settings_event_t ev;
        ui_settings_close();
        begin_state(&st, MUSE_STATUS_READY, "online", 1, 0, 1);
        ui_draw(&st, 1000);
        ui_settings_open();
        f += !ui_settings_is_open();

        // navigation clamps at both ends
        ui_settings_input(KEY_DOWN, 0, 1000);
        ui_settings_input(KEY_DOWN, 0, 1000);
        ui_settings_input(KEY_DOWN, 0, 1000);
        f += s_set_sel != 2;
        ui_settings_input(KEY_UP, 0, 1000);
        f += s_set_sel != 1;
        ui_settings_input(KEY_UP, 0, 1000);
        ui_settings_input(KEY_UP, 0, 1000);
        f += s_set_sel != 0;

        // hold-repeat: 380 ms delay, then 70 ms per step
        ui_settings_input(KEY_DOWN, 0, 2000); // -> 1, repeat due at 2380
        ui_settings_input(0, KEY_DOWN, 2300); // too early
        f += s_set_sel != 1;
        ui_settings_input(0, KEY_DOWN, 2400); // -> 2
        f += s_set_sel != 2;
        ui_settings_input(0, 0, 2500);        // release resets repeat

        // A on row 0 emits AUTOROTATE=1 and keeps the sheet open
        ui_settings_input(KEY_UP, 0, 3000); // -> 1
        ui_settings_input(KEY_UP, 0, 3000); // -> 0
        evs = 0;
        ui_settings_input(KEY_A, 0, 3000);
        while (ui_settings_take(&ev)) {
            evs++;
            f += !(ev.type == UI_SET_EV_AUTOROTATE && ev.value == 1);
        }
        f += evs != 1 || !ui_settings_is_open();

        // row 1 cycles orientation and reports the target rotation
        ui_settings_input(KEY_DOWN, 0, 3100); // -> 1
        for (int rot = 0; rot < 3; rot++) {
            ui_set_rotation(rot);
            ui_settings_input(KEY_A, 0, 3200);
            evs = 0;
            while (ui_settings_take(&ev)) {
                evs++;
                f += !(ev.type == UI_SET_EV_ROTATION && ev.value == (rot + 1) % 3);
            }
            f += evs != 1;
        }
        ui_set_rotation(0);
        // left/right on the orientation row cycle it too
        ui_settings_input(KEY_RIGHT, 0, 3300);
        evs = 0;
        while (ui_settings_take(&ev)) {
            evs++;
            f += ev.type != UI_SET_EV_ROTATION;
        }
        f += evs != 1;

        // forget pairing: first A arms, B disarms without closing
        ui_settings_input(KEY_DOWN, 0, 4000); // -> 2
        ui_settings_input(KEY_DOWN, 0, 4000);
        evs = 0;
        ui_settings_input(KEY_A, 0, 4000);
        while (ui_settings_take(&ev)) evs++;
        f += evs != 0 || s_set_confirm != 1;
        ui_settings_input(KEY_B, 0, 4100);
        f += s_set_confirm != 0 || !ui_settings_is_open();

        // timeout: an expired confirmation disarms; the next A re-arms
        ui_settings_input(KEY_A, 0, 5000); // arms until 9000
        f += s_set_confirm != 1;
        ui_settings_input(0, 0, 8999);
        f += s_set_confirm != 1;
        ui_settings_input(0, 0, 9000);
        f += s_set_confirm != 0;
        evs = 0;
        ui_settings_input(KEY_A, 0, 9100); // re-arms, no FORGET
        while (ui_settings_take(&ev)) evs++;
        f += evs != 0 || s_set_confirm != 1;

        // wrap-safe expiry across the 32-bit boundary
        ui_settings_close();
        ui_settings_open();
        ui_draw(&st, 0xFFFFF000u);
        ui_settings_input(KEY_DOWN, 0, 0xFFFFF000u);
        ui_settings_input(KEY_DOWN, 0, 0xFFFFF000u);
        ui_settings_input(KEY_A, 0, 0xFFFFF000u); // arms until 0xFFFFFFA0
        ui_settings_input(0, 0, 0xFFFFFF00u);
        f += s_set_confirm != 1;
        ui_settings_input(0, 0, 0x00000050u);
        f += s_set_confirm != 0;

        // second A within the window fires FORGET and closes the sheet
        ui_draw(&st, 20000);
        ui_settings_input(KEY_A, 0, 20000); // arms until 24000
        evs = 0;
        ui_settings_input(KEY_A, 0, 21000);
        while (ui_settings_take(&ev)) {
            evs++;
            f += ev.type != UI_SET_EV_FORGET;
        }
        f += evs != 1 || ui_settings_is_open();

        // closing clears an armed confirmation
        ui_settings_open();
        ui_settings_input(KEY_DOWN, 0, 22000);
        ui_settings_input(KEY_DOWN, 0, 22000);
        ui_settings_input(KEY_A, 0, 22000);
        ui_settings_close();
        ui_settings_open();
        ui_settings_input(KEY_DOWN, 0, 22000);
        ui_settings_input(KEY_DOWN, 0, 22000);
        evs = 0;
        ui_settings_input(KEY_A, 0, 22000); // re-arms, no FORGET
        while (ui_settings_take(&ev)) evs++;
        f += evs != 0 || s_set_confirm != 1;
        ui_settings_close();

        // disabled forget row without credentials is inert
        begin_state(&st, MUSE_STATUS_IDLE, "starting...", 0, 1, 0);
        ui_draw(&st, 23000);
        ui_settings_open();
        ui_settings_input(KEY_DOWN, 0, 23000);
        ui_settings_input(KEY_DOWN, 0, 23000);
        evs = 0;
        ui_settings_input(KEY_A, 0, 23000);
        while (ui_settings_take(&ev)) evs++;
        f += evs != 0 || s_set_confirm != 0;
        ui_settings_close();

        // touch: tap activates a row (release at 0,0 still lands); drag cancels
        begin_state(&st, MUSE_STATUS_READY, "online", 1, 0, 1);
        ui_draw(&st, 30000);
        ui_settings_open();
        float ty = settings_list_y() + SET_ROW_H / 2.0f;
        ui_handle_touch(1, 0, 0, 100, (int)ty);
        ui_handle_touch(0, 1, 0, 100, (int)ty);
        ui_handle_touch(0, 0, 1, 0, 0);
        evs = 0;
        while (ui_settings_take(&ev)) {
            evs++;
            f += !(ev.type == UI_SET_EV_AUTOROTATE && ev.value == 1);
        }
        f += evs != 1;
        ui_handle_touch(1, 0, 0, 100, (int)ty);
        ui_handle_touch(0, 1, 0, 100, (int)ty + 10);
        ui_handle_touch(0, 0, 1, 0, 0);
        evs = 0;
        while (ui_settings_take(&ev)) evs++;
        f += evs != 0;

        // rotated (CW) touch mapping: canvas (u,v) = (100, ty) -> physical
        // px = v, py = 240 - u
        ui_set_rotation(1);
        ui_draw(&st, 30000);
        ui_handle_touch(1, 0, 0, (int)ty, 140);
        ui_handle_touch(0, 0, 1, 0, 0);
        ui_set_rotation(0);
        evs = 0;
        while (ui_settings_take(&ev)) evs++;
        f += evs != 1;

        // rotated (CCW) touch mapping: canvas (u,v) = (100, ty) -> physical
        // px = 320 - v, py = u
        ui_set_rotation(2);
        ui_draw(&st, 30000);
        ui_handle_touch(1, 0, 0, 320 - (int)ty, 100);
        ui_handle_touch(0, 0, 1, 0, 0);
        ui_set_rotation(0);
        evs = 0;
        while (ui_settings_take(&ev)) evs++;
        f += evs != 1;

        // draw budget with the sheet open at every rotation
        for (int rot = 0; rot < 3; rot++) {
            ui_set_rotation(rot);
            ui_settings_open();
            count = images = 0;
            ui_draw(&st, 31000);
            if (images > C2D_DEFAULT_MAX_OBJECTS)
                f++;
        }
        ui_set_rotation(0);
        ui_settings_close();
        printf("%s settings sheet navigation, events, confirm, touch and draw budget\n", f ? "FAIL" : "PASS");
        failures += f != 0;
    }
    ui_shutdown();
    return failures?1:0;
}
