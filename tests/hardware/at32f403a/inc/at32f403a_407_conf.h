/*
 * Minimal AT32F403A_407 peripheral configuration for nyausb hardware tests.
 * Only headers needed by CMSIS system file and nyausb SoC glue are included;
 * Artery driver .c files are not compiled in.
 */
#ifndef __AT32F403A_407_CONF_H
#define __AT32F403A_407_CONF_H

#include "at32f403a_407_crm.h"
#include "at32f403a_407_gpio.h"
#include "at32f403a_407_acc.h"
#include "at32f403a_407_usb.h"

/* Internal HICK is 8 MHz by default; HEXT is not used by USB backend. */
#ifndef HICK_VALUE
#define HICK_VALUE 8000000U
#endif
#ifndef HEXT_VALUE
#define HEXT_VALUE 8000000U
#endif

#endif /* __AT32F403A_407_CONF_H */
