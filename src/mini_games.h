#ifndef MINI_GAMES_H
#define MINI_GAMES_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    GAME_SNAKE = 0,
    GAME_JUMP,
    GAME_PONG,
    GAME_BREAKOUT,
    GAME_SPACE,
    GAME_DINO,
    GAME_CAR_RACE,
    GAME_TETRIS,
    GAME_TANK,
    GAME_GAP_FILL,
    GAME_FROGGER,
    GAME_COUNT
} game_id_t;

typedef enum {
    GB_NONE = 0,
    GB_UP,
    GB_DOWN,
    GB_LEFT,
    GB_RIGHT,
    GB_OK,
    GB_BACK
} game_btn_t;

void mini_games_start(game_id_t id, uint32_t seed);

// Returns false if user pressed BACK (exit game), true otherwise.
// Sets *new_score > 0 when a score event occurs (e.g. food eaten).
bool mini_games_step(game_btn_t btn, bool down_held, uint32_t now_ms,
                     uint16_t *out_score, bool *eat_chirp);

// Advances the active game using an onboard AI controller (for ambient shows).
// Auto-restarts silently on game over; does not emit audio or save high scores.
void mini_games_ai_step(uint32_t now_ms);

#endif // MINI_GAMES_H
