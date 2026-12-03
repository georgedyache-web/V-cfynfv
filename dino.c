#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <input/input.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TICK_MS 33 // ~30 FPS
#define GROUND_Y 54
#define DINO_X 10
#define DINO_W 10
#define STAND_H 12
#define DUCK_H 7
#define MAX_OBS 3
#define GRAVITY 0.5f
#define JUMP_V 5.0f

typedef enum {
    ModeMenu,
    ModeGame,
    ModeOver,
} Mode;

typedef enum {
    TimeDay,
    TimeNight,
    TimeAuto,
} TimeMode;

typedef struct {
    float x;
    uint8_t w, h;
    uint8_t by; // height of the bottom above the ground
    bool bird;
    bool active;
} Obstacle;

typedef struct {
    FuriMutex* mutex;
    Mode mode;

    // settings
    uint8_t sel; // selected menu row
    uint8_t speed; // 1..5
    TimeMode time_mode;
    uint8_t cycle; // 1..5 (speed of day/night switching)

    // game state
    float dino_y, vy;
    bool on_ground, ducking;
    Obstacle obs[MAX_OBS];
    float cur_speed, dist, since_spawn, next_gap, scroll, cloud_x;
    uint32_t score, high, frame, dn_ticks;
    bool night;
} State;

static const float SPEEDS[5] = {1.8f, 2.4f, 3.0f, 3.6f, 4.4f};
// How many ticks day/night lasts before an instant switch (30 ticks = 1 s)
static const uint16_t CYCLE_TICKS[5] = {240, 150, 90, 45, 15};

static uint32_t rnd(uint32_t n) {
    return furi_hal_random_get() % n;
}

static void game_start(State* s) {
    s->mode = ModeGame;
    s->dino_y = 0;
    s->vy = 0;
    s->on_ground = true;
    s->ducking = false;
    memset(s->obs, 0, sizeof(s->obs));
    s->cur_speed = SPEEDS[s->speed - 1];
    s->dist = 0;
    s->since_spawn = 0;
    s->next_gap = 80;
    s->scroll = 0;
    s->cloud_x = 90;
    s->score = 0;
    s->frame = 0;
    s->dn_ticks = 0;
    s->night = (s->time_mode == TimeNight);
}

static void spawn_obstacle(State* s) {
    for(int i = 0; i < MAX_OBS; i++) {
        Obstacle* o = &s->obs[i];
        if(o->active) continue;
        o->active = true;
        o->x = 128;
        if(s->score > 150 && rnd(4) == 0) {
            o->bird = true;
            o->w = 12;
            o->h = 6;
            o->by = 8; // needs a jump or a duck
        } else {
            o->bird = false;
            o->w = 9;
            o->h = rnd(2) ? 14 : 10;
            o->by = 0;
        }
        return;
    }
}

static bool check_hit(State* s) {
    uint8_t dh = s->ducking && s->on_ground ? DUCK_H : STAND_H;
    float dl = DINO_X + 2, dr = DINO_X + DINO_W - 2;
    float db = s->dino_y + 1, dt = s->dino_y + dh - 1;
    for(int i = 0; i < MAX_OBS; i++) {
        Obstacle* o = &s->obs[i];
        if(!o->active) continue;
        float ol = o->x + 1, orr = o->x + o->w - 1;
        float ob = o->by, ot = o->by + o->h - 1;
        if(dr > ol && dl < orr && dt > ob && db < ot) return true;
    }
    return false;
}

static void game_tick(State* s) {
    s->frame++;

    // speed rises gradually
    s->cur_speed = SPEEDS[s->speed - 1] + fminf(s->score / 500.0f, 2.5f);
    s->dist += s->cur_speed;
    s->score = (uint32_t)(s->dist / 8.0f);
    s->scroll += s->cur_speed;
    s->cloud_x -= s->cur_speed * 0.3f;
    if(s->cloud_x < -16) s->cloud_x = 128 + rnd(60);

    // dino physics
    if(!s->on_ground) {
        s->dino_y += s->vy;
        s->vy -= GRAVITY;
        if(s->ducking) s->vy -= 0.6f; // fast drop
        if(s->dino_y <= 0) {
            s->dino_y = 0;
            s->vy = 0;
            s->on_ground = true;
        }
    }

    // obstacles
    for(int i = 0; i < MAX_OBS; i++) {
        Obstacle* o = &s->obs[i];
        if(!o->active) continue;
        o->x -= s->cur_speed;
        if(o->x < -20) o->active = false;
    }
    s->since_spawn += s->cur_speed;
    if(s->since_spawn >= s->next_gap) {
        spawn_obstacle(s);
        s->since_spawn = 0;
        s->next_gap = 28 * s->cur_speed + rnd((uint32_t)(20 * s->cur_speed));
    }

    // day / night: instant switch ("blinking")
    if(s->time_mode == TimeAuto) {
        s->dn_ticks++;
        if(s->dn_ticks >= CYCLE_TICKS[s->cycle - 1]) {
            s->dn_ticks = 0;
            s->night = !s->night;
        }
    } else {
        s->night = (s->time_mode == TimeNight);
    }

    if(check_hit(s)) {
        s->mode = ModeOver;
        if(s->score > s->high) s->high = s->score;
    }
}

/* ---------- drawing ---------- */

static void draw_dino(Canvas* c, State* s, bool night) {
    bool duck = s->ducking && s->on_ground;
    uint8_t h = duck ? DUCK_H : STAND_H;
    int x = DINO_X;
    int top = GROUND_Y - (int)s->dino_y - h;
    bool step = (s->frame / 4) % 2;

    if(!duck) {
        canvas_draw_box(c, x + 4, top, 6, 5); // head
        canvas_draw_box(c, x + 1, top + 4, 7, 5); // body
        canvas_draw_box(c, x, top + 5, 2, 2); // tail
        canvas_draw_box(c, x + 8, top + 7, 2, 1); // arm
        if(s->on_ground && s->mode == ModeGame) {
            canvas_draw_box(c, x + 2, top + 9, 2, step ? 3 : 2);
            canvas_draw_box(c, x + 5, top + 9, 2, step ? 2 : 3);
        } else {
            canvas_draw_box(c, x + 2, top + 9, 2, 3);
            canvas_draw_box(c, x + 5, top + 9, 2, 3);
        }
        // eye
        canvas_set_color(c, night ? ColorBlack : ColorWhite);
        canvas_draw_dot(c, x + 8, top + 1);
    } else {
        canvas_draw_box(c, x + 6, top, 6, 4); // head
        canvas_draw_box(c, x, top + 2, 8, 3); // body
        canvas_draw_box(c, x + 1, top + 5, 2, step ? 2 : 1);
        canvas_draw_box(c, x + 5, top + 5, 2, step ? 1 : 2);
        canvas_set_color(c, night ? ColorBlack : ColorWhite);
        canvas_draw_dot(c, x + 10, top + 1);
    }
    canvas_set_color(c, night ? ColorWhite : ColorBlack);
}

static void draw_obstacle(Canvas* c, State* s, Obstacle* o) {
    int x = (int)o->x;
    int top = GROUND_Y - o->by - o->h;
    if(!o->bird) {
        canvas_draw_box(c, x + 3, top, 3, o->h); // stem
        canvas_draw_box(c, x, top + 3, 2, 5); // left arm
        canvas_draw_box(c, x + 1, top + 6, 3, 2);
        canvas_draw_box(c, x + 7, top + 1, 2, 5); // right arm
        canvas_draw_box(c, x + 5, top + 4, 3, 2);
    } else {
        bool up = (s->frame / 5) % 2;
        canvas_draw_box(c, x + 2, top + 2, 9, 2); // body
        canvas_draw_box(c, x, top + 2, 3, 1); // beak
        canvas_draw_box(c, x + 5, up ? top : top + 4, 3, 2); // wing
    }
}

static void draw_world(Canvas* c, State* s) {
    bool night = s->night;
    canvas_clear(c);
    if(night) {
        canvas_set_color(c, ColorBlack);
        canvas_draw_box(c, 0, 0, 128, 64);
        canvas_set_color(c, ColorWhite);
        // moon and stars
        canvas_draw_circle(c, 22, 16, 4);
        canvas_draw_dot(c, 60, 12);
        canvas_draw_dot(c, 85, 24);
        canvas_draw_dot(c, 45, 30);
        canvas_draw_dot(c, 105, 36);
        canvas_draw_dot(c, 70, 38);
    } else {
        canvas_set_color(c, ColorBlack);
        // cloud
        int cx = (int)s->cloud_x;
        canvas_draw_box(c, cx, 20, 14, 3);
        canvas_draw_box(c, cx + 3, 18, 7, 2);
    }

    // ground
    canvas_draw_line(c, 0, GROUND_Y + 1, 127, GROUND_Y + 1);
    for(int i = 0; i < 6; i++) {
        int bx = 127 - (((int)s->scroll + i * 29) % 128);
        canvas_draw_dot(c, bx, GROUND_Y + 4);
        canvas_draw_dot(c, bx + 1, GROUND_Y + 4);
        canvas_draw_dot(c, (bx + 17) % 128, GROUND_Y + 7);
    }

    for(int i = 0; i < MAX_OBS; i++) {
        if(s->obs[i].active) draw_obstacle(c, s, &s->obs[i]);
    }
    draw_dino(c, s, night);

    // score
    char buf[40];
    canvas_set_font(c, FontSecondary);
    snprintf(buf, sizeof(buf), "HI %05lu  %05lu", (unsigned long)s->high, (unsigned long)s->score);
    canvas_draw_str_aligned(c, 126, 2, AlignRight, AlignTop, buf);

    if(s->mode == ModeOver) {
        canvas_set_font(c, FontPrimary);
        canvas_draw_str_aligned(c, 64, 28, AlignCenter, AlignCenter, "GAME OVER");
        canvas_set_font(c, FontSecondary);
        canvas_draw_str_aligned(c, 64, 40, AlignCenter, AlignCenter, "OK - retry   Back - menu");
    }
}

static void draw_menu_row(Canvas* c, int idx, int sel, const char* label, const char* value) {
    int base = 22 + idx * 12;
    if(idx == sel) {
        canvas_set_color(c, ColorBlack);
        canvas_draw_box(c, 0, base - 9, 128, 12);
        canvas_set_color(c, ColorWhite);
    } else {
        canvas_set_color(c, ColorBlack);
    }
    canvas_draw_str(c, 6, base, label);
    if(value) canvas_draw_str_aligned(c, 122, base, AlignRight, AlignBottom, value);
    canvas_set_color(c, ColorBlack);
}

static void draw_menu(Canvas* c, State* s) {
    canvas_clear(c);
    canvas_set_color(c, ColorBlack);
    canvas_set_font(c, FontSecondary);
    canvas_draw_str_aligned(c, 64, 1, AlignCenter, AlignTop, "DINO  (no internet)");
    canvas_set_font(c, FontPrimary);

    char v[16];
    snprintf(v, sizeof(v), "< %d >", s->speed);
    draw_menu_row(c, 0, s->sel, "Speed", v);

    const char* tm = s->time_mode == TimeDay ? "Day" : s->time_mode == TimeNight ? "Night" : "Auto";
    snprintf(v, sizeof(v), "< %s >", tm);
    draw_menu_row(c, 1, s->sel, "Day/Night", v);

    snprintf(v, sizeof(v), "< %d >", s->cycle);
    draw_menu_row(c, 2, s->sel, "Switch speed", v);

    draw_menu_row(c, 3, s->sel, "START", NULL);
}

static void draw_cb(Canvas* canvas, void* ctx) {
    State* s = ctx;
    furi_mutex_acquire(s->mutex, FuriWaitForever);
    if(s->mode == ModeMenu) {
        draw_menu(canvas, s);
    } else {
        draw_world(canvas, s);
    }
    furi_mutex_release(s->mutex);
}

/* ---------- input ---------- */

static void input_cb(InputEvent* ev, void* ctx) {
    FuriMessageQueue* q = ctx;
    furi_message_queue_put(q, ev, 0);
}

static void change_setting(State* s, int d) {
    if(s->sel == 0) {
        int v = s->speed + d;
        s->speed = v < 1 ? 1 : v > 5 ? 5 : v;
    } else if(s->sel == 1) {
        s->time_mode = (TimeMode)((s->time_mode + 3 + d) % 3);
    } else if(s->sel == 2) {
        int v = s->cycle + d;
        s->cycle = v < 1 ? 1 : v > 5 ? 5 : v;
    }
}

// returns false when the app should exit
static bool handle_input(State* s, InputEvent* e) {
    if(e->key == InputKeyBack) {
        if(e->type == InputTypeShort) {
            if(s->mode == ModeMenu) return false;
            s->mode = ModeMenu;
        }
        return true;
    }

    if(s->mode == ModeMenu) {
        if(e->type == InputTypePress || e->type == InputTypeRepeat) {
            switch(e->key) {
            case InputKeyUp:
                s->sel = (s->sel + 3) % 4;
                break;
            case InputKeyDown:
                s->sel = (s->sel + 1) % 4;
                break;
            case InputKeyLeft:
                change_setting(s, -1);
                break;
            case InputKeyRight:
                change_setting(s, 1);
                break;
            case InputKeyOk:
                game_start(s);
                break;
            default:
                break;
            }
        }
    } else if(s->mode == ModeGame) {
        if((e->key == InputKeyUp || e->key == InputKeyOk) && e->type == InputTypePress) {
            if(s->on_ground) {
                s->vy = JUMP_V;
                s->on_ground = false;
                s->dino_y = 0.1f;
            }
        } else if(e->key == InputKeyDown) {
            if(e->type == InputTypePress) s->ducking = true;
            if(e->type == InputTypeRelease) s->ducking = false;
        }
    } else { // ModeOver
        if(e->key == InputKeyOk && e->type == InputTypePress) game_start(s);
    }
    return true;
}

int32_t dino_app(void* p) {
    UNUSED(p);

    State* s = malloc(sizeof(State));
    memset(s, 0, sizeof(State));
    s->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    s->mode = ModeMenu;
    s->speed = 3;
    s->time_mode = TimeAuto;
    s->cycle = 3;

    FuriMessageQueue* q = furi_message_queue_alloc(8, sizeof(InputEvent));
    ViewPort* vp = view_port_alloc();
    view_port_draw_callback_set(vp, draw_cb, s);
    view_port_input_callback_set(vp, input_cb, q);
    Gui* gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(gui, vp, GuiLayerFullscreen);

    InputEvent ev;
    bool run = true;
    uint32_t last = furi_get_tick();

    while(run) {
        FuriStatus st = furi_message_queue_get(q, &ev, 5);
        furi_mutex_acquire(s->mutex, FuriWaitForever);
        if(st == FuriStatusOk) run = handle_input(s, &ev);
        if(s->mode == ModeGame && furi_get_tick() - last >= TICK_MS) {
            last = furi_get_tick();
            game_tick(s);
        } else if(s->mode != ModeGame) {
            last = furi_get_tick();
        }
        furi_mutex_release(s->mutex);
        view_port_update(vp);
    }

    gui_remove_view_port(gui, vp);
    view_port_free(vp);
    furi_record_close(RECORD_GUI);
    furi_message_queue_free(q);
    furi_mutex_free(s->mutex);
    free(s);
    return 0;
}
