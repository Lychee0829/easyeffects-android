// Minimal Android audio_effect legacy ABI definitions, vendored from the
// public AOSP audio_effect.h / audio.h headers (Apache-2.0). Only what is
// needed by the EasyEffects Android legacy effect library.
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct effect_uuid_s {
    uint32_t timeLow;
    uint16_t timeMid;
    uint16_t timeHiAndVersion;
    uint16_t clockSeq;
    uint8_t node[6];
} effect_uuid_t;

typedef effect_uuid_t audio_uuid_t;

typedef struct audio_buffer_s {
    size_t frameCount;
    union {
        void* raw;
        int32_t* s32;
        int16_t* s16;
        uint8_t* u8;
        float* f32;
    };
} audio_buffer_t;

typedef struct buffer_provider_s {
    int32_t (*get_buffer)(void* cookie, int32_t size, audio_buffer_t* buffer);
    int32_t (*release_buffer)(void* cookie, audio_buffer_t* buffer);
    void* cookie;
} buffer_provider_t;

enum {
    EFFECT_BUFFER_ACCESS_WRITE = 0,
    EFFECT_BUFFER_ACCESS_READ = 1,
    EFFECT_BUFFER_ACCESS_ACCUMULATE = 2,
};

enum {
    EFFECT_CONFIG_BUFFER = 1 << 0,
    EFFECT_CONFIG_SMP_RATE = 1 << 1,
    EFFECT_CONFIG_CHANNELS = 1 << 2,
    EFFECT_CONFIG_FORMAT = 1 << 3,
    EFFECT_CONFIG_ACC_MODE = 1 << 4,
    EFFECT_CONFIG_ALL = EFFECT_CONFIG_BUFFER | EFFECT_CONFIG_SMP_RATE | EFFECT_CONFIG_CHANNELS |
                        EFFECT_CONFIG_FORMAT | EFFECT_CONFIG_ACC_MODE,
};

typedef struct buffer_config_s {
    audio_buffer_t buffer;
    uint32_t samplingRate;
    uint32_t channels;  // audio_channel_mask_t
    buffer_provider_t bufferProvider;
    uint8_t format;     // audio_format_t
    uint8_t accessMode;
    uint16_t mask;
} buffer_config_t;

typedef struct effect_config_s {
    buffer_config_t inputCfg;
    buffer_config_t outputCfg;
} effect_config_t;

enum {
    EFFECT_CMD_INIT = 0,
    EFFECT_CMD_SET_CONFIG,
    EFFECT_CMD_RESET,
    EFFECT_CMD_ENABLE,
    EFFECT_CMD_DISABLE,
    EFFECT_CMD_SET_PARAM,
    EFFECT_CMD_SET_PARAM_DEFERRED,
    EFFECT_CMD_SET_PARAM_COMMIT,
    EFFECT_CMD_GET_PARAM,
    EFFECT_CMD_SET_DEVICE,
    EFFECT_CMD_SET_VOLUME,
    EFFECT_CMD_SET_AUDIO_MODE,
    EFFECT_CMD_SET_CONFIG_REVERSE,
    EFFECT_CMD_SET_INPUT_DEVICE,
    EFFECT_CMD_GET_CONFIG,
    EFFECT_CMD_GET_CONFIG_REVERSE,
    EFFECT_CMD_GET_FEATURE_SUPPORTED_CONFIGS,
    EFFECT_CMD_GET_FEATURE_CONFIG,
    EFFECT_CMD_SET_FEATURE_CONFIG,
    EFFECT_CMD_SET_AUDIO_SOURCE,
    EFFECT_CMD_OFFLOAD,
    EFFECT_CMD_DUMP,
    EFFECT_CMD_FIRST_PROPRIETARY = 0x10000,
};

typedef struct effect_param_s {
    int32_t status;
    uint32_t psize;
    uint32_t vsize;
    char data[];  // parameter id (int32) followed by value; value offset = (psize+3)&~3
} effect_param_t;

#define EFFECT_CONTROL_API_VERSION 0x00020000
#define EFFECT_LIBRARY_API_VERSION_3_0 0x00030000
#define EFFECT_LIBRARY_API_VERSION_3_1 0x00030001
#define AUDIO_EFFECT_LIBRARY_TAG 0x41454c54u  // 'AELT'

typedef struct effect_interface_s effect_interface_s;
typedef struct effect_descriptor_s effect_descriptor_t;
typedef effect_interface_s** effect_handle_t;

struct effect_interface_s {
    int32_t (*process)(effect_handle_t self, audio_buffer_t* inBuffer, audio_buffer_t* outBuffer);
    int32_t (*command)(effect_handle_t self, uint32_t cmdCode, uint32_t cmdSize, void* pCmdData,
                       uint32_t* replySize, void* pReplyData);
    int32_t (*get_descriptor)(effect_handle_t self, effect_descriptor_t* pDescriptor);
    int32_t (*process_reverse)(effect_handle_t self, audio_buffer_t* inBuffer,
                               audio_buffer_t* outBuffer);
};

struct effect_descriptor_s {
    effect_uuid_t type;
    effect_uuid_t uuid;
    uint32_t apiVersion;
    uint32_t flags;
    uint16_t cpuLoad;
    uint16_t memoryUsage;
    char name[64];
    char implementor[64];
};

// Descriptor flags (audio_effect-base.h values).
#define EFFECT_FLAG_TYPE_SHIFT 0
#define EFFECT_FLAG_TYPE_MASK 0x00000007u
#define EFFECT_FLAG_TYPE_INSERT 0x00000000u
#define EFFECT_FLAG_TYPE_AUXILIARY 0x00000001u
#define EFFECT_FLAG_TYPE_REPLACE 0x00000002u
#define EFFECT_FLAG_TYPE_PRE_PROC 0x00000003u
#define EFFECT_FLAG_TYPE_POST_PROC 0x00000004u
#define EFFECT_FLAG_INSERT_SHIFT 3
#define EFFECT_FLAG_INSERT_MASK 0x00000018u
#define EFFECT_FLAG_INSERT_ANY 0x00000000u
#define EFFECT_FLAG_INSERT_FIRST 0x00000008u
#define EFFECT_FLAG_INSERT_LAST 0x00000010u
#define EFFECT_FLAG_INSERT_EXCLUSIVE 0x00000018u
#define EFFECT_FLAG_VOLUME_SHIFT 6
#define EFFECT_FLAG_VOLUME_MASK 0x000000c0u
#define EFFECT_FLAG_VOLUME_CTRL 0x00000040u
#define EFFECT_FLAG_VOLUME_IND 0x00000080u
#define EFFECT_FLAG_VOLUME_MONITOR 0x000000c0u
#define EFFECT_FLAG_DEVICE_SHIFT 9
#define EFFECT_FLAG_DEVICE_MASK 0x00000200u
#define EFFECT_FLAG_DEVICE_IND 0x00000200u
#define EFFECT_FLAG_INPUT_SHIFT 12
#define EFFECT_FLAG_INPUT_MASK 0x00003000u
#define EFFECT_FLAG_INPUT_DIRECT 0x00001000u
#define EFFECT_FLAG_INPUT_PROVIDER 0x00002000u
#define EFFECT_FLAG_INPUT_BOTH 0x00003000u
#define EFFECT_FLAG_OUTPUT_SHIFT 14
#define EFFECT_FLAG_OUTPUT_MASK 0x0000c000u
#define EFFECT_FLAG_OUTPUT_DIRECT 0x00004000u
#define EFFECT_FLAG_OUTPUT_PROVIDER 0x00008000u
#define EFFECT_FLAG_OUTPUT_BOTH 0x0000c000u
#define EFFECT_FLAG_HW_ACC_SHIFT 16
#define EFFECT_FLAG_HW_ACC_MASK 0x00030000u
#define EFFECT_FLAG_HW_ACC_SIMPLE 0x00010000u
#define EFFECT_FLAG_HW_ACC_TUNNEL 0x00020000u
#define EFFECT_FLAG_AUDIO_MODE_IND 0x00040000u
#define EFFECT_FLAG_AUDIO_SOURCE_IND 0x00100000u
#define EFFECT_FLAG_OFFLOAD_SUPPORTED 0x00400000u
#define EFFECT_FLAG_NO_PROCESS 0x00800000u

// Audio format values (audio_format_t).
#define AE_AUDIO_FORMAT_PCM_16_BIT 0x1
#define AE_AUDIO_FORMAT_PCM_FLOAT 0x5

// Audio channel mask has popcount == channel count.
#define AE_AUDIO_CHANNEL_OUT_MONO 0x1
#define AE_AUDIO_CHANNEL_OUT_STEREO 0x3

typedef struct audio_effect_library_s {
    uint32_t tag;
    uint32_t version;
    const char* name;
    const char* implementor;
    int32_t (*create_effect)(const effect_uuid_t* uuid, int32_t sessionId, int32_t ioId,
                             effect_handle_t* pHandle);
    int32_t (*release_effect)(effect_handle_t handle);
    int32_t (*get_descriptor)(const effect_uuid_t* uuid, effect_descriptor_t* pDescriptor);
    int32_t (*create_effect_3_1)(const effect_uuid_t* uuid, int32_t sessionId, int32_t ioId,
                                 int32_t deviceId, effect_handle_t* pHandle);
} audio_effect_library_t;

#define AUDIO_EFFECT_LIBRARY_INFO_SYM_AS_STR "AELI"
#define AUDIO_EFFECT_LIBRARY_INFO_SYM AELI

#ifdef __cplusplus
}  // extern "C"
#endif
