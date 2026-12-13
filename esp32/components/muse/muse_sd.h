/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

/*
 * The board's microSD card (muse_board_t.sd_spi), FAT, at MUSE_SD_ROOT. Never
 * formatted: a card that doesn't mount stays as it is. Thread-safe; a failed
 * mount is retried on the next call, at most every few seconds.
 */

#define MUSE_SD_ROOT "/sdcard"

/* Whether the board has a card slot at all. */
bool muse_sd_available(void);

/* Powers the card and mounts it, if it isn't already. */
esp_err_t muse_sd_mount(void);

/* Unmounts it and switches its supply off (a write failed: the card may be out). */
void muse_sd_unmount(void);

bool muse_sd_mounted(void);

/* The card's free and total space in MB; false when it isn't mounted. */
bool muse_sd_space(uint32_t *free_mb, uint32_t *total_mb);
