#ifndef PROSUMER_APP_H
#define PROSUMER_APP_H

#include <stdbool.h>

void prosumer_surplus_str(char *buf, int len);

void prosumer_soc_str(char *buf, int len);

int prosumer_set_source(const char *src);

const char *prosumer_source(void);

void prosumer_on_allocate(const char *from, const char *to, const char *amount);

bool prosumer_override_active(void);

#endif
