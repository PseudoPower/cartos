#ifndef CARTOS_REPLAY_H
#define CARTOS_REPLAY_H

/* Drives a desk from a script. Time moves only when the script says so, and
 * everything runs on one thread, so a script always plays out the same way.
 * One command a line, # starts a comment:
 *
 *   tap TEXT | tap X Y        press and release; TEXT is any part of a label
 *   hold TEXT | hold X Y      long enough for a long press
 *   swipe left|right|up|down  across the middle
 *   finger X Y | TEXT   down, or there if it is down already; stays
 *   lift X Y | TEXT     there, and up
 *   press KEY [MS]           a key of the device: left, middle, right, volume-up, volume-down, boot
 *   key back|menu|select|prev|next|home
 *   wait MS                   lets time pass
 *   shot FILE.png
 *   mark                      remembers the picture for the next two
 *   same | changed
 *   count                     from here on, for the next one
 *   drawn N                   so many pictures
 *   buzzes N MS               the motor ran so often since the last time, at last for MS; "buzzes 0"
 *   see TEXT | miss TEXT      a label with this text is or is not visible
 *   app ID                    is in front
 *   audio idle|loading|playing|paused|ended|error
 *   no-gaps                   the sound has never been interrupted
 *   stopped exited|preflight|load|fault|fallback
 *
 * After each command everything that can happen without time passing does.
 * Once the host has stopped, only shot, see, miss and stopped make sense. */
#include "cart_sim_pcm.h"
#include "desk.h"

typedef struct {
    uint64_t       now_us;
    cart_sim_pcm_t pcm;
} replay_t;

uint64_t replay_now(void *replay);
void     replay_init(replay_t *r);
/* The application has been started. False, explained on stderr, at the first
 * command that cannot be done or does not hold. */
bool     replay_run(replay_t *r, desk_t *d, const char *path);

#endif /* CARTOS_REPLAY_H */
