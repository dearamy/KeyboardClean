#pragma once
#include <devioctl.h>

#define KC_DEVICE_PATH L"\\\\.\\KeyboardCleanFilter"
#define KC_PROTOCOL_VERSION 1u
#define KC_DEVICE_TYPE 0x8000u
#define KC_QUERY CTL_CODE(KC_DEVICE_TYPE, 0x800, METHOD_BUFFERED, FILE_READ_ACCESS)
#define KC_BEGIN CTL_CODE(KC_DEVICE_TYPE, 0x801, METHOD_BUFFERED, FILE_WRITE_ACCESS)
#define KC_END CTL_CODE(KC_DEVICE_TYPE, 0x802, METHOD_BUFFERED, FILE_WRITE_ACCESS)

typedef enum KC_STOP_REASON {
    KcStopNone,
    KcStopRequested,
    KcStopTimeout,
    KcStopShortcut,
    KcStopOwnerClosed,
    KcStopPower,
    KcStopEmergency
} KC_STOP_REASON;

typedef struct KC_BEGIN_REQUEST {
    unsigned long Version;
    unsigned long TimeoutMilliseconds;
} KC_BEGIN_REQUEST;

typedef struct KC_STATUS {
    unsigned long Version;
    unsigned long ConnectedKeyboardStacks;
    unsigned long Active;
    unsigned long Reason;
    unsigned long RemainingMilliseconds;
    unsigned long KeyboardPacketsBlocked;
} KC_STATUS;
