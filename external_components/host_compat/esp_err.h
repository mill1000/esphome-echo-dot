#pragma once
// Host shim for the ESP-IDF esp_err.h: the error type and the codes the audio
// components use. Values match ESP-IDF so behaviour is identical.

#ifdef __cplusplus
extern "C" {
#endif

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL -1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x104
#define ESP_ERR_NOT_SUPPORTED 0x106

#ifdef __cplusplus
}
#endif
