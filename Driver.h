#pragma once

#include <ntddk.h>
#include <wdf.h>
#include <vhf.h>
#include <kbdmou.h>
#include <ntdd8042.h>
#include <ntstrsafe.h>
#include <stdarg.h>

#include "HidDescriptor.h"
#include "AlpsV3.h"

#define ALPS_POOL_TAG               'splA'
#define ALPS_RING_CAPACITY          64
#define ALPS_PS2_CMD_TIMEOUT_MS     300

#if DBG
static __inline VOID
AlpsLogImpl(
    _In_ ULONG Level,
    _In_z_ PCCH Format,
    ...
    )
{
    CHAR buf[256];
    va_list args;

    va_start(args, Format);
    if (NT_SUCCESS(RtlStringCbVPrintfA(buf, sizeof(buf), Format, args))) {
        DbgPrintEx(DPFLTR_IHVDRIVER_ID, Level, "AlpsPtpBridge: %s\n", buf);
    }
    va_end(args);
}
#define AlpsLogInfo(...) AlpsLogImpl(DPFLTR_INFO_LEVEL, __VA_ARGS__)
#define AlpsLogErr(...)  AlpsLogImpl(DPFLTR_ERROR_LEVEL, __VA_ARGS__)
#else
#define AlpsLogInfo(...) ((void)0)
#define AlpsLogErr(...)  ((void)0)
#endif

typedef struct _ALPS_PACKET_RING {
    UCHAR Frames[ALPS_RING_CAPACITY][ALPS_V3_PACKET_SIZE];
    volatile LONG Head;
    volatile LONG Tail;
} ALPS_PACKET_RING, *PALPS_PACKET_RING;

typedef struct _DEVICE_CONTEXT {
    WDFDEVICE WdfDevice;
    WDFIOTARGET LowerTarget;

    /* Virtual HID Framework (VHF) */
    VHFHANDLE VhfHandle;
    BOOLEAN VhfStarted;
    volatile LONG InputMode;            /* PTP_INPUT_MODE_* (0x00 or 0x03) */
    volatile LONG SelectiveReporting;   /* PTP_SELECTIVE_* (default 0x03) */

    /* Upper mouclass connection (saved from IOCTL_INTERNAL_MOUSE_CONNECT) */
    CONNECT_DATA UpperConnectData;

    /* Lower i8042prt ISR hook state (saved from IOCTL_INTERNAL_I8042_HOOK_MOUSE) */
    PI8042_MOUSE_ISR UpperIsrRoutine;
    PVOID UpperContext;
    PI8042_ISR_WRITE_PORT IsrWritePort;
    PI8042_QUEUE_PACKET QueueMousePacket;
    PVOID CallContext;
    volatile LONG HookInstalled;

    /* ISR 6-byte frame assembler (accessed only at DIRQL under i8042prt ISR lock) */
    UCHAR IsrFrame[ALPS_V3_PACKET_SIZE];
    ULONG IsrByteIndex;

    /* SPSC packet ring buffer: ISR writes Head, PacketDpc (under RingLock) writes Tail */
    KSPIN_LOCK RingLock;
    ALPS_PACKET_RING PacketRing;
    WDFDPC PacketDpc;

    /* Synchronous PS/2 command transaction state */
    WDFWAITLOCK Ps2CmdLock;
    KEVENT Ps2CmdEvent;
    WDFDPC Ps2CmdDpc;
    volatile LONG Ps2CmdActive;
    volatile LONG WriteAckPending;
    volatile LONG ActivateRawAfterAck;
    volatile ULONG Ps2ExpectedRespCount;
    volatile ULONG Ps2RespIndex;
    UCHAR Ps2RespBuffer[4];

    /* Hardware initialization workitem (PASSIVE_LEVEL) */
    WDFWORKITEM InitWorkItem;
    volatile LONG DeviceInD0;
    volatile LONG InitInProgress;
    ULONG InitDelayMs;

    /* ALPS v3 protocol and Semi-MT -> PTP state machine (guarded by StateLock) */
    KSPIN_LOCK StateLock;
    ALPS_V3_STATE AlpsState;

    /* Lightweight registry diagnostics (written at PASSIVE_LEVEL by DiagWorkItem) */
    WDFWORKITEM DiagWorkItem;
    volatile LONG DiagConnectCount;
    volatile LONG DiagHookCount;
    volatile LONG DiagInitRuns;
    volatile LONG DiagInitStatus;
    volatile LONG DiagFailStep;
    volatile LONG DiagFailCmd;
    volatile LONG DiagFailStage;
    volatile LONG DiagFirstFailStatus;
    volatile LONG DiagCmdCount;
    volatile LONG DiagCmdLog;
    volatile LONG DiagRespIndex;
    volatile LONG DiagLastMouseState;
    volatile LONG DiagCaptureTrace;
    volatile LONG DiagTraceCount;
    UCHAR DiagTraceBytes[16];
    UCHAR DiagTraceStates[16];
    volatile LONG DiagIsrByteCount;
    volatile LONG DiagPacketCount;
    volatile LONG DiagPtpReportCount;
    volatile LONG DiagLastPkt03;
    volatile LONG DiagLastPkt45;
    volatile LONG DiagMinX;
    volatile LONG DiagMaxX;
    volatile LONG DiagMinY;
    volatile LONG DiagMaxY;
    volatile LONG DiagBtnPressCount;
    volatile LONG DiagBtnRelCount;
    volatile LONG DiagLastBtnPressPkt03;
    volatile LONG DiagLastBtnPressPkt45;
    volatile LONG DiagLastBtnRelPkt03;
    volatile LONG DiagLastBtnRelPkt45;
} DEVICE_CONTEXT, *PDEVICE_CONTEXT;

WDF_DECLARE_CONTEXT_TYPE_WITH_NAME(DEVICE_CONTEXT, GetDeviceContext)

/* Driver.c */
DRIVER_INITIALIZE DriverEntry;
EVT_WDF_DRIVER_DEVICE_ADD AlpsEvtDriverDeviceAdd;
EVT_WDF_DEVICE_PREPARE_HARDWARE AlpsEvtDevicePrepareHardware;
EVT_WDF_DEVICE_RELEASE_HARDWARE AlpsEvtDeviceReleaseHardware;
EVT_WDF_DEVICE_D0_ENTRY AlpsEvtDeviceD0Entry;
EVT_WDF_DEVICE_D0_EXIT AlpsEvtDeviceD0Exit;
EVT_WDF_WORKITEM AlpsDiagWorkItemRoutine;

VOID
AlpsQueueDiagUpdate(
    _In_ PDEVICE_CONTEXT DevCtx
    );

VOID
AlpsSubmitPtpReport(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ const PTP_INPUT_REPORT* Report
    );

VOID
AlpsSubmitMouseReport(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ const PTP_MOUSE_REPORT* Report
    );

/* Ps2Filter.c */
NTSTATUS
AlpsPs2FilterInitialize(
    _In_ PDEVICE_CONTEXT DevCtx
    );

VOID
AlpsPs2QueueHardwareInit(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ ULONG DelayMs
    );

EVT_WDF_IO_QUEUE_IO_INTERNAL_DEVICE_CONTROL AlpsEvtIoInternalDeviceControl;
EVT_WDF_DPC AlpsPacketDpcRoutine;
EVT_WDF_DPC AlpsPs2CmdDpcRoutine;
EVT_WDF_WORKITEM AlpsInitWorkItemRoutine;

VOID
AlpsMouseServiceCallback(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PMOUSE_INPUT_DATA InputDataStart,
    _In_ PMOUSE_INPUT_DATA InputDataEnd,
    _Inout_ PULONG InputDataConsumed
    );

BOOLEAN
AlpsMouseIsrHook(
    _In_ PVOID IsrContext,
    _In_ PMOUSE_INPUT_DATA CurrentInput,
    _In_ POUTPUT_PACKET CurrentOutput,
    _In_ UCHAR StatusByte,
    _In_ PUCHAR DataByte,
    _Inout_ PBOOLEAN ContinueProcessing,
    _In_ PMOUSE_STATE MouseState,
    _In_ PMOUSE_RESET_SUBSTATE ResetSubState
    );

NTSTATUS
AlpsPs2SendCommand(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ UCHAR Command,
    _In_opt_ const UCHAR* ParamOut,
    _In_ ULONG ParamOutLen,
    _Out_writes_opt_(ParamInLen) UCHAR* ParamIn,
    _In_ ULONG ParamInLen
    );
