#ifndef VOICE_H
#define VOICE_H

void voice_start(const char *who);
const char *voice_end(int send);
void voice_keep(void);
int voice_stop(void);
int voice_fd(void);
void voice_tick(void);
void voice_flush(void);
void ui_voice(const char *chat, const char *state, long seconds, int level);

#endif
