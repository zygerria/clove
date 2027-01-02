#ifndef RTC_H
#define RTC_H

#include <netinet/in.h>
#include <stddef.h>
#include <stdint.h>

enum { RTC_MIX = 32, RTC_VOICE = 1100 };

extern char rtc_error[160];
extern void (*rtc_sound)(const unsigned char *p, size_t n, uint32_t at, uint32_t who);

int rtc_open(int socket, const struct sockaddr_in *relay, const char *user, const char *pass,
    int caller);
int rtc_gathered(void);
int rtc_self(char *out, size_t size, const char *address);
int rtc_peer(const char *name, const char *pass, const char *setup, const char *print,
    int kind, const unsigned char *mix);
int rtc_candidate(const char *address, unsigned long rank);
int rtc_read(void);
int rtc_tick(void);
int rtc_send(const unsigned char *p, size_t n, uint32_t at);
void rtc_lost(unsigned long expected, unsigned long gone);
void rtc_close(void);

#endif
