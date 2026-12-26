/* SPDX-License-Identifier: GPL-3.0-or-later */
/**
 * @file app_main.c
 * @brief Pocket Pal: four mini apps and one agent that works them all by voice.
 */
#include "kode.h"

#include "pal.h"

KODE_APP_MANIFEST("Pocket Pal", "ai,media");

void app_main(void)
{
    kode_init();
    shell_run();
}
