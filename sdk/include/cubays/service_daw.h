#pragma once
#include <cubays/cubays.h>

#define CU_SVC_DAW_NAME "cubays.daw"
#define CU_DAW_API_VERSION 1

/* Limited transport and MIDI commands. UI thread only. 1 = accepted by
   Cubase, 0 = rejected, -1 = unknown action. File actions open a dialog. */
typedef struct CuDawApi {
    uint32_t abiVersion, structSize, flags, reserved;
    int (*run)(const char* action);
} CuDawApi;
