#include <ntddk.h>
#include <kbdmou.h>
#include <ntddkbd.h>
#include <wdf.h>
#include "protocol.h"

#define KC_KEY_COUNT 768u
#define KC_INVALID_KEY KC_KEY_COUNT
#define KC_MS 10000ull
#define KC_HOLD_TIME (2000ull * KC_MS)

typedef struct KEYBOARD_FILTER {
    CONNECT_DATA Upper;
    BOOLEAN Added;
    BOOLEAN Connected;
    BOOLEAN Down[KC_KEY_COUNT];
    BOOLEAN Suppressed[KC_KEY_COUNT];
    ULONG Held;
} KEYBOARD_FILTER;
WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(KEYBOARD_FILTER, KeyboardFilter)

typedef struct SESSION {
    KSPIN_LOCK Lock;
    WDFFILEOBJECT Owner;
    KEYBOARD_FILTER* Holding;
    ULONGLONG Deadline;
    ULONGLONG HeldSince;
    ULONG Connected;
    ULONG Held;
    ULONG Forwarding;
    ULONG Blocked;
    KC_STOP_REASON Reason;
} SESSION;

static SESSION Session;

DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD KcAddKeyboard;
EVT_WDF_DEVICE_D0_EXIT KcKeyboardD0Exit;
EVT_WDF_OBJECT_CONTEXT_CLEANUP KcKeyboardCleanup;
EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL KcKeyboardControl;
EVT_WDF_REQUEST_COMPLETION_ROUTINE KcConnected;
EVT_WDF_IO_QUEUE_IO_DEVICE_CONTROL KcControlRequest;
EVT_WDF_FILE_CLEANUP KcOwnerClosed;
EVT_WDF_TIMER KcTimer;

static WDFDEVICE Control;
static WDFWAITLOCK DeviceListLock;
static ULONG DeviceCount;
static NTSTATUS KcCreateControl(_In_ WDFDRIVER driver);
static const UNICODE_STRING ControlSddl = RTL_CONSTANT_STRING(L"D:P(A;;GA;;;SY)(A;;GA;;;BA)");
static const UNICODE_STRING ControlName = RTL_CONSTANT_STRING(L"\\Device\\KeyboardCleanFilter");
static const UNICODE_STRING ControlLink = RTL_CONSTANT_STRING(L"\\DosDevices\\Global\\KeyboardCleanFilter");

// Called with Session.Lock held. The suppressed bitmap belongs to each device
// and survives the deadline so a release or repeat cannot leak after unlocking.
static VOID KcStop(_In_ KC_STOP_REASON reason)
{
    if (Session.Owner == NULL) return;
    Session.Owner = NULL;
    Session.Holding = NULL;
    Session.HeldSince = 0;
    Session.Reason = reason;
}

static VOID KcCheckDeadline(_In_ ULONGLONG now)
{
    if (Session.Owner == NULL) return;
    if (now >= Session.Deadline) KcStop(KcStopTimeout);
    else if (Session.Holding != NULL && now - Session.HeldSince >= KC_HOLD_TIME) KcStop(KcStopShortcut);
}

VOID KcTimer(_In_ WDFTIMER timer)
{
    KIRQL irql;
    UNREFERENCED_PARAMETER(timer);
    KeAcquireSpinLock(&Session.Lock, &irql);
    KcCheckDeadline(KeQueryInterruptTime());
    KeReleaseSpinLock(&Session.Lock, irql);
}

static ULONG KcKey(_In_ const KEYBOARD_INPUT_DATA* packet)
{
    if (packet->MakeCode >= KEYBOARD_OVERRUN_MAKE_CODE) return KC_INVALID_KEY;
    if (packet->Flags & KEY_E1) return 0x200u + packet->MakeCode;
    if (packet->Flags & KEY_E0) return 0x100u + packet->MakeCode;
    return packet->MakeCode;
}

static VOID KcChangeKey(_Inout_ KEYBOARD_FILTER* keyboard, _In_ ULONG key, _In_ BOOLEAN down)
{
    if (key == KC_INVALID_KEY || keyboard->Down[key] == down) return;
    keyboard->Down[key] = down;
    if (down) { ++keyboard->Held; ++Session.Held; }
    else { --keyboard->Held; --Session.Held; }
}

static VOID KcLockedKey(_Inout_ KEYBOARD_FILTER* keyboard, _In_ ULONG key, _In_ BOOLEAN down,
                        _In_ ULONGLONG now)
{
    BOOLEAN fresh = key != KC_INVALID_KEY && down && !keyboard->Down[key];
    KcChangeKey(keyboard, key, down);
    if (key != KC_INVALID_KEY) keyboard->Suppressed[key] = down;
    ++Session.Blocked;

    const BOOLEAN control = keyboard->Down[0x1d] || keyboard->Down[0x11d];
    const BOOLEAN alt = keyboard->Down[0x38] || keyboard->Down[0x138];
    const BOOLEAN shift = keyboard->Down[0x2a] || keyboard->Down[0x36];
    if (key == 0x153 && fresh && control && alt) {
        KcStop(KcStopEmergency);
        return;
    }
    if (key == 0x25 && fresh && control && alt && shift && keyboard->Held == 4) {
        Session.Holding = keyboard;
        Session.HeldSince = now;
    } else if (Session.Holding == keyboard &&
               (!control || !alt || !shift || !keyboard->Down[0x25] || fresh)) {
        Session.Holding = NULL;
    }
}

static VOID KcServiceCallback(_In_ PDEVICE_OBJECT object,
                              _In_ PKEYBOARD_INPUT_DATA start, _In_ PKEYBOARD_INPUT_DATA end,
                              _Inout_ PULONG consumed)
{
    WDFDEVICE device = WdfWdmDeviceGetWdfDeviceHandle(object);
    KEYBOARD_FILTER* keyboard = KeyboardFilter(device);
    PSERVICE_CALLBACK_ROUTINE upper = (PSERVICE_CALLBACK_ROUTINE)keyboard->Upper.ClassService;
    PKEYBOARD_INPUT_DATA packet;

    for (packet = start; packet != end; ++packet) {
        KIRQL irql;
        ULONG forwarded = 0;
        BOOLEAN suppress = FALSE;
        const ULONG key = KcKey(packet);
        const BOOLEAN down = (packet->Flags & KEY_BREAK) == 0;
        const ULONGLONG now = KeQueryInterruptTime();

        KeAcquireSpinLock(&Session.Lock, &irql);
        KcCheckDeadline(now);
        if (Session.Owner != NULL) {
            KcLockedKey(keyboard, key, down, now);
            suppress = TRUE;
        } else if (key != KC_INVALID_KEY && keyboard->Suppressed[key]) {
            KcChangeKey(keyboard, key, down);
            keyboard->Suppressed[key] = down;
            suppress = TRUE;
        } else {
            ++Session.Forwarding;
        }
        KeReleaseSpinLock(&Session.Lock, irql);

        if (!suppress) {
            upper(keyboard->Upper.ClassDeviceObject, packet, packet + 1, &forwarded);
            KeAcquireSpinLock(&Session.Lock, &irql);
            if (forwarded) KcChangeKey(keyboard, key, down);
            --Session.Forwarding;
            KeReleaseSpinLock(&Session.Lock, irql);
            if (!forwarded) break;
        }
        ++*consumed;
    }
}

VOID KcConnected(_In_ WDFREQUEST request, _In_ WDFIOTARGET target,
                  _In_ PWDF_REQUEST_COMPLETION_PARAMS result, _In_ WDFCONTEXT context)
{
    KIRQL irql;
    KEYBOARD_FILTER* keyboard = KeyboardFilter((WDFDEVICE)context);
    UNREFERENCED_PARAMETER(target);

    KeAcquireSpinLock(&Session.Lock, &irql);
    if (NT_SUCCESS(result->IoStatus.Status)) {
        keyboard->Connected = TRUE;
        ++Session.Connected;
    } else {
        RtlZeroMemory(&keyboard->Upper, sizeof(keyboard->Upper));
    }
    KeReleaseSpinLock(&Session.Lock, irql);
    WdfRequestCompleteWithInformation(request, result->IoStatus.Status, result->IoStatus.Information);
}

VOID KcKeyboardControl(_In_ WDFQUEUE queue, _In_ WDFREQUEST request, _In_ size_t outputLength,
                        _In_ size_t inputLength, _In_ ULONG code)
{
    WDFDEVICE device = WdfIoQueueGetDevice(queue);
    KEYBOARD_FILTER* keyboard = KeyboardFilter(device);
    NTSTATUS status;
    UNREFERENCED_PARAMETER(outputLength);
    UNREFERENCED_PARAMETER(inputLength);

    if (code == IOCTL_INTERNAL_KEYBOARD_CONNECT) {
        PCONNECT_DATA connect = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*connect), (PVOID*)&connect, NULL);
        if (!NT_SUCCESS(status)) {
            WdfRequestComplete(request, status);
            return;
        }
        if (keyboard->Upper.ClassService != NULL) {
            WdfRequestComplete(request, STATUS_SHARING_VIOLATION);
            return;
        }
        keyboard->Upper = *connect;
        connect->ClassDeviceObject = WdfDeviceWdmGetDeviceObject(device);
#pragma warning(suppress: 4152)
        connect->ClassService = KcServiceCallback;
        WdfRequestFormatRequestUsingCurrentType(request);
        WdfRequestSetCompletionRoutine(request, KcConnected, device);
        if (!WdfRequestSend(request, WdfDeviceGetIoTarget(device), NULL)) {
            *connect = keyboard->Upper;
            RtlZeroMemory(&keyboard->Upper, sizeof(keyboard->Upper));
            WdfRequestComplete(request, WdfRequestGetStatus(request));
        }
        return;
    }

    WDF_REQUEST_SEND_OPTIONS options;
    WDF_REQUEST_SEND_OPTIONS_INIT(&options, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
    WdfRequestFormatRequestUsingCurrentType(request);
    if (!WdfRequestSend(request, WdfDeviceGetIoTarget(device), &options))
        WdfRequestComplete(request, WdfRequestGetStatus(request));
}

static VOID KcResetKeyboard(_Inout_ KEYBOARD_FILTER* keyboard)
{
    KIRQL irql;
    KeAcquireSpinLock(&Session.Lock, &irql);
    if (keyboard->Connected) KcStop(KcStopPower);
    Session.Held -= keyboard->Held;
    keyboard->Held = 0;
    RtlZeroMemory(keyboard->Down, sizeof(keyboard->Down));
    RtlZeroMemory(keyboard->Suppressed, sizeof(keyboard->Suppressed));
    KeReleaseSpinLock(&Session.Lock, irql);
}

NTSTATUS KcKeyboardD0Exit(_In_ WDFDEVICE device, _In_ WDF_POWER_DEVICE_STATE target)
{
    UNREFERENCED_PARAMETER(target);
    KcResetKeyboard(KeyboardFilter(device));
    return STATUS_SUCCESS;
}

VOID KcKeyboardCleanup(_In_ WDFOBJECT object)
{
    KEYBOARD_FILTER* keyboard = KeyboardFilter((WDFDEVICE)object);
    KIRQL irql;
    KcResetKeyboard(keyboard);
    KeAcquireSpinLock(&Session.Lock, &irql);
    if (keyboard->Connected) --Session.Connected;
    KeReleaseSpinLock(&Session.Lock, irql);
    if (!keyboard->Added) return;
    WdfWaitLockAcquire(DeviceListLock, NULL);
    if (--DeviceCount == 0 && Control) {
        WdfObjectDelete(Control);
        Control = NULL;
    }
    WdfWaitLockRelease(DeviceListLock);
}

NTSTATUS KcAddKeyboard(_In_ WDFDRIVER driver, _Inout_ PWDFDEVICE_INIT init)
{
    WDF_PNPPOWER_EVENT_CALLBACKS power;
    WDF_OBJECT_ATTRIBUTES attributes;
    WDF_IO_QUEUE_CONFIG queue;
    WDFDEVICE device;
    NTSTATUS status;
    WdfFdoInitSetFilter(init);
    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&power);
    power.EvtDeviceD0Exit = KcKeyboardD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(init, &power);
    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&attributes, KEYBOARD_FILTER);
    attributes.EvtCleanupCallback = KcKeyboardCleanup;
    attributes.ExecutionLevel = WdfExecutionLevelPassive;
    status = WdfDeviceCreate(&init, &attributes, &device);
    if (!NT_SUCCESS(status)) return status;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchParallel);
    queue.EvtIoInternalDeviceControl = KcKeyboardControl;
    status = WdfIoQueueCreate(device, &queue, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) return status;
    WdfWaitLockAcquire(DeviceListLock, NULL);
    if (!Control) (VOID)KcCreateControl(driver);
    ++DeviceCount;
    KeyboardFilter(device)->Added = TRUE;
    WdfWaitLockRelease(DeviceListLock);
    return STATUS_SUCCESS;
}

VOID KcOwnerClosed(_In_ WDFFILEOBJECT owner)
{
    KIRQL irql;
    KeAcquireSpinLock(&Session.Lock, &irql);
    if (Session.Owner == owner) KcStop(KcStopOwnerClosed);
    KeReleaseSpinLock(&Session.Lock, irql);
}

VOID KcControlRequest(_In_ WDFQUEUE queue, _In_ WDFREQUEST request, _In_ size_t outputLength,
                       _In_ size_t inputLength, _In_ ULONG code)
{
    NTSTATUS status = STATUS_INVALID_DEVICE_REQUEST;
    ULONG_PTR written = 0;
    KIRQL irql;
    UNREFERENCED_PARAMETER(queue);
    UNREFERENCED_PARAMETER(outputLength);
    UNREFERENCED_PARAMETER(inputLength);

    if (code == KC_BEGIN) {
        const KC_BEGIN_REQUEST* begin = NULL;
        status = WdfRequestRetrieveInputBuffer(request, sizeof(*begin), (PVOID*)&begin, NULL);
        if (NT_SUCCESS(status)) {
            const ULONG time = begin->TimeoutMilliseconds;
            if (begin->Version != KC_PROTOCOL_VERSION || (time != 60000 && time != 600000)) {
                status = STATUS_INVALID_PARAMETER;
            } else {
                KeAcquireSpinLock(&Session.Lock, &irql);
                KcCheckDeadline(KeQueryInterruptTime());
                if (!Session.Connected) status = STATUS_DEVICE_NOT_READY;
                else if (Session.Owner || Session.Held || Session.Forwarding) status = STATUS_DEVICE_BUSY;
                else {
                    Session.Owner = WdfRequestGetFileObject(request);
                    Session.Deadline = KeQueryInterruptTime() + time * KC_MS;
                    Session.Blocked = 0;
                    Session.Reason = KcStopNone;
                }
                KeReleaseSpinLock(&Session.Lock, irql);
            }
        }
    } else if (code == KC_QUERY) {
        KC_STATUS* reply = NULL;
        status = WdfRequestRetrieveOutputBuffer(request, sizeof(*reply), (PVOID*)&reply, NULL);
        if (NT_SUCCESS(status)) {
            KeAcquireSpinLock(&Session.Lock, &irql);
            const ULONGLONG now = KeQueryInterruptTime();
            KcCheckDeadline(now);
            reply->Version = KC_PROTOCOL_VERSION;
            reply->ConnectedKeyboardStacks = Session.Connected;
            reply->Active = Session.Owner != NULL;
            reply->Reason = Session.Reason;
            reply->RemainingMilliseconds = reply->Active
                ? (ULONG)((Session.Deadline - now + KC_MS - 1) / KC_MS) : 0;
            reply->KeyboardPacketsBlocked = Session.Blocked;
            KeReleaseSpinLock(&Session.Lock, irql);
            written = sizeof(*reply);
        }
    } else if (code == KC_END) {
        KeAcquireSpinLock(&Session.Lock, &irql);
        status = STATUS_SUCCESS;
        if (Session.Owner == WdfRequestGetFileObject(request)) KcStop(KcStopRequested);
        else if (Session.Owner != NULL) status = STATUS_ACCESS_DENIED;
        KeReleaseSpinLock(&Session.Lock, irql);
    }
    WdfRequestCompleteWithInformation(request, status, written);
}

static NTSTATUS KcCreateControl(_In_ WDFDRIVER driver)
{
    WDF_FILEOBJECT_CONFIG file;
    WDF_TIMER_CONFIG timerConfig;
    WDF_OBJECT_ATTRIBUTES timerAttributes;
    WDF_IO_QUEUE_CONFIG queue;
    WDFTIMER timer;
    PWDFDEVICE_INIT init = WdfControlDeviceInitAllocate(driver, &ControlSddl);
    if (!init) return STATUS_INSUFFICIENT_RESOURCES;
    WdfDeviceInitSetDeviceType(init, KC_DEVICE_TYPE);
    WdfDeviceInitSetExclusive(init, TRUE);
    WdfDeviceInitSetCharacteristics(init, FILE_DEVICE_SECURE_OPEN, FALSE);
    WDF_FILEOBJECT_CONFIG_INIT(&file, WDF_NO_EVENT_CALLBACK, WDF_NO_EVENT_CALLBACK, KcOwnerClosed);
    WdfDeviceInitSetFileObjectConfig(init, &file, WDF_NO_OBJECT_ATTRIBUTES);
    NTSTATUS status = WdfDeviceInitAssignName(init, &ControlName);
    if (NT_SUCCESS(status)) status = WdfDeviceCreate(&init, WDF_NO_OBJECT_ATTRIBUTES, &Control);
    if (init) WdfDeviceInitFree(init);
    if (!NT_SUCCESS(status)) return status;
    status = WdfDeviceCreateSymbolicLink(Control, &ControlLink);
    if (!NT_SUCCESS(status)) goto failed;
    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queue, WdfIoQueueDispatchSequential);
    queue.EvtIoDeviceControl = KcControlRequest;
    status = WdfIoQueueCreate(Control, &queue, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) goto failed;
    WDF_TIMER_CONFIG_INIT_PERIODIC(&timerConfig, KcTimer, 50);
    timerConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&timerAttributes);
    timerAttributes.ParentObject = Control;
    status = WdfTimerCreate(&timerConfig, &timerAttributes, &timer);
    if (!NT_SUCCESS(status)) goto failed;
    WdfTimerStart(timer, WDF_REL_TIMEOUT_IN_MS(50));
    WdfControlFinishInitializing(Control);
    return STATUS_SUCCESS;
failed:
    WdfObjectDelete(Control);
    Control = NULL;
    return status;
}

NTSTATUS DriverEntry(_In_ PDRIVER_OBJECT object, _In_ PUNICODE_STRING registry)
{
    WDF_DRIVER_CONFIG config;
    WDFDRIVER driver;
    WDF_OBJECT_ATTRIBUTES attributes;
    KeInitializeSpinLock(&Session.Lock);
    WDF_DRIVER_CONFIG_INIT(&config, KcAddKeyboard);
    NTSTATUS status = WdfDriverCreate(object, registry, WDF_NO_OBJECT_ATTRIBUTES, &config, &driver);
    if (!NT_SUCCESS(status)) return status;
    WDF_OBJECT_ATTRIBUTES_INIT(&attributes);
    return WdfWaitLockCreate(&attributes, &DeviceListLock);
}
