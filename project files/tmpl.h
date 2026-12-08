
#ifndef TMPL_H
#define TMPL_H

// Headers
#include "main.h"
#include "seg7.h"

// Enumeration definitions

enum player_e
{
    PLAYER_A,
    PLAYER_B,
    PLAYER_QUANTITY
};

enum map_segment_e
{
    STILL,
    MISS,
    HIT,
    CURSOR
};

enum map_type_e
{
    SHIP,
    SHOT,
    MAP_TYPE_QUANTITY
};

enum game_state_e
{
    STATE_START,
    STATE_P1_PLACE,
    STATE_P2_PLACE,
    STATE_P1_TURN,
    STATE_P2_TURN,
    STATE_RESULT
};

enum seg7_segments_e
{
    SEG7_TOP          = (1 << 0),
    SEG7_TOP_RIGHT    = (1 << 1),
    SEG7_BOTTOM_RIGHT = (1 << 2),
    SEG7_BOTTOM       = (1 << 3),
    SEG7_BOTTOM_LEFT  = (1 << 4),
    SEG7_TOP_LEFT     = (1 << 5),
    SEG7_MIDDLE       = (1 << 6),
    SEG7_DOT          = (1 << 7)
};

// Structure definitions

typedef struct
{
    unsigned char horizontal[3][8];
    unsigned char vertical[2][16];
} map;

typedef struct
{
    int boats;
    map maps[MAP_TYPE_QUANTITY];
} player;

typedef void (fn_state)(void);

// Public function declarations

void input_poll(void);
void game_logic(void);
void timer_step(void);
void draw_board(map _map);

#endif /* TMPL_H */
