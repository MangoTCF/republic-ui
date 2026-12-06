#pragma once

#include <stddef.h>

#define WRSR_MOD_METADATA_SERVICE "wrsr.mod_metadata"
#define WRSR_MOD_METADATA_VERSION 1u

#ifdef __cplusplus
extern "C" {
#endif

typedef struct WrsrModSetting {
    const wchar_t* name;
    const wchar_t* (*value)(void* user);
    void* user;
} WrsrModSetting;

typedef struct WrsrModMetadata {
    // The TesmioLoader plugin filename without its .dll suffix.
    const char* pluginId;
    const wchar_t* description;
    const wchar_t* author;
    const WrsrModSetting* settings;
    size_t settingCount;
} WrsrModMetadata;

typedef struct WrsrModIntegerSetting {
    const char* pluginId;
    const char* id;
    const wchar_t* name;
    const wchar_t* description;
    int minimum, maximum, step, defaultValue;
    // Nonzero if a successful write takes effect the next time the game starts.
    int requiresRestart;
    int (*get)(void* user);
    // Return nonzero after storing the value. Leave it unchanged on failure.
    int (*set)(void* user, int value);
    void* user;
} WrsrModIntegerSetting;

typedef struct WrsrModRussianText {
    const char* pluginId;
    // Exact fallback string used in a registered description or setting label.
    const wchar_t* english;
    const wchar_t* russian;
} WrsrModRussianText;

typedef struct WrsrModMetadataApi {
    size_t size;
    // Call during TsmPluginStart. The strings, array and callbacks must outlive
    // the game session. Values are read on the GUI thread when viewing a mod.
    int (*describe)(const WrsrModMetadata*);
    // Available when size covers this member. Register once in Start. Strings
    // and callbacks must outlive the game session.
    int (*addInteger)(const WrsrModIntegerSetting*);
    // Optional. Call during Start and keep all strings alive for the session.
    int (*addRussianText)(const WrsrModRussianText*);
} WrsrModMetadataApi;

#ifdef __cplusplus
}
#endif
