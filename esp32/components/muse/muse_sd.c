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

#include "muse_sd.h"

#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "muse_board.h"
#include "sdmmc_cmd.h"

static const char *TAG = "muse_sd";

#define RETRY_US (5 * 1000000LL)   /* between failed mounts */

static SemaphoreHandle_t s_lock;
static sdmmc_card_t *s_card;
static bool s_powered;
static int64_t s_retry_at;

static void lock(void)
{
    static portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    if (!s_lock) {
        taskENTER_CRITICAL(&mux);
        if (!s_lock) {
            s_lock = xSemaphoreCreateMutex();
        }
        taskEXIT_CRITICAL(&mux);
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void)
{
    xSemaphoreGive(s_lock);
}

static void power(bool on)
{
    if (muse_board->sd_power && s_powered != on && muse_board->sd_power(on) == ESP_OK) {
        s_powered = on;
    }
}

bool muse_sd_available(void)
{
    return muse_board && muse_board->sd_spi;
}

esp_err_t muse_sd_mount(void)
{
    if (!muse_sd_available()) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    lock();
    esp_err_t err = ESP_OK;
    if (s_card) {
        goto out;
    }
    if (esp_timer_get_time() < s_retry_at) {
        err = ESP_ERR_INVALID_STATE;
        goto out;
    }
    power(true);
    vTaskDelay(pdMS_TO_TICKS(50));   /* the card's supply settles */
    const spi_bus_config_t bus = {
        .sclk_io_num = muse_board->sd_sclk,
        .mosi_io_num = muse_board->sd_mosi,
        .miso_io_num = muse_board->sd_miso,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = muse_board->sd_max_transfer > 4000 ? muse_board->sd_max_transfer : 4000,
    };
    err = spi_bus_initialize(muse_board->sd_host, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {   /* another device on it opened it first */
        ESP_LOGW(TAG, "SPI bus: %s", esp_err_to_name(err));
        goto fail;
    }
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = muse_board->sd_host;
    host.max_freq_khz = 20000;
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = muse_board->sd_host;
    slot.gpio_cs = muse_board->sd_cs;
    const esp_vfs_fat_sdmmc_mount_config_t config = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 32 * 1024,
    };
    err = esp_vfs_fat_sdspi_mount(MUSE_SD_ROOT, &host, &slot, &config, &s_card);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "card mounted at %s: %s, %llu MB", MUSE_SD_ROOT, s_card->cid.name,
                 (unsigned long long)s_card->csd.capacity * s_card->csd.sector_size / (1024 * 1024));
        goto out;
    }
    ESP_LOGW(TAG, "no card: %s", esp_err_to_name(err));
fail:
    s_card = NULL;
    power(false);
    s_retry_at = esp_timer_get_time() + RETRY_US;
out:
    unlock();
    return err;
}

void muse_sd_unmount(void)
{
    if (!muse_sd_available()) {
        return;
    }
    lock();
    if (s_card) {
        esp_vfs_fat_sdcard_unmount(MUSE_SD_ROOT, s_card);
        s_card = NULL;
        ESP_LOGI(TAG, "card unmounted");
    }
    power(false);
    unlock();
}

bool muse_sd_mounted(void)
{
    return s_card != NULL;
}

bool muse_sd_space(uint32_t *free_mb, uint32_t *total_mb)
{
    uint64_t total = 0, free = 0;
    if (!s_card || esp_vfs_fat_info(MUSE_SD_ROOT, &total, &free) != ESP_OK) {
        return false;
    }
    *free_mb = (uint32_t)(free / (1024 * 1024));
    *total_mb = (uint32_t)(total / (1024 * 1024));
    return true;
}
