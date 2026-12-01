#include "Driver.h"

static PVOID
AlpsRetrieveInternalInputBuffer(
    _In_ WDFREQUEST Request,
    _In_ size_t RequiredSize
    )
{
    PVOID buf = NULL;
    size_t length = 0;

    if (NT_SUCCESS(WdfRequestRetrieveInputBuffer(Request, RequiredSize, &buf, &length)) &&
        buf != NULL && length >= RequiredSize) {
        return buf;
    }

    {
        PIRP irp = WdfRequestWdmGetIrp(Request);
        PIO_STACK_LOCATION irpSp = IoGetCurrentIrpStackLocation(irp);
        if (irpSp->Parameters.DeviceIoControl.InputBufferLength >= RequiredSize &&
            irpSp->Parameters.DeviceIoControl.Type3InputBuffer != NULL) {
            return irpSp->Parameters.DeviceIoControl.Type3InputBuffer;
        }
    }

    return NULL;
}

static VOID
AlpsHookMouseCompletionRoutine(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context
    )
{
    PDEVICE_CONTEXT devCtx = (PDEVICE_CONTEXT)Context;
    NTSTATUS status = Params->IoStatus.Status;

    UNREFERENCED_PARAMETER(Target);

    if (NT_SUCCESS(status)) {
        InterlockedExchange(&devCtx->HookInstalled, 1);
        AlpsLogInfo("IOCTL_INTERNAL_I8042_HOOK_MOUSE installed");
        AlpsQueueDiagUpdate(devCtx);
        if (InterlockedCompareExchange(&devCtx->DeviceInD0, 0, 0) != 0) {
            AlpsPs2QueueHardwareInit(devCtx, 350);
        }
    } else {
        AlpsLogErr("IOCTL_INTERNAL_I8042_HOOK_MOUSE failed: 0x%08X", status);
        AlpsQueueDiagUpdate(devCtx);
    }

    WdfRequestComplete(Request, status);
}

static VOID
AlpsEnableMouseCompletionRoutine(
    _In_ WDFREQUEST Request,
    _In_ WDFIOTARGET Target,
    _In_ PWDF_REQUEST_COMPLETION_PARAMS Params,
    _In_ WDFCONTEXT Context
    )
{
    PDEVICE_CONTEXT devCtx = (PDEVICE_CONTEXT)Context;
    NTSTATUS status = Params->IoStatus.Status;

    UNREFERENCED_PARAMETER(Target);

    if (NT_SUCCESS(status) &&
        InterlockedCompareExchange(&devCtx->HookInstalled, 0, 0) != 0 &&
        InterlockedCompareExchange(&devCtx->DeviceInD0, 0, 0) != 0 &&
        InterlockedCompareExchange(&devCtx->AlpsState.RawModeActive, 0, 0) == 0) {
        AlpsPs2QueueHardwareInit(devCtx, 350);
    }

    WdfRequestComplete(Request, status);
}

NTSTATUS
AlpsPs2FilterInitialize(
    _In_ PDEVICE_CONTEXT DevCtx
    )
{
    NTSTATUS status;
    WDF_IO_QUEUE_CONFIG queueConfig;
    WDF_DPC_CONFIG dpcConfig;
    WDF_WORKITEM_CONFIG workItemConfig;
    WDF_OBJECT_ATTRIBUTES objAttrs;

    KeInitializeSpinLock(&DevCtx->RingLock);
    KeInitializeSpinLock(&DevCtx->StateLock);
    KeInitializeEvent(&DevCtx->Ps2CmdEvent, NotificationEvent, FALSE);

    WDF_OBJECT_ATTRIBUTES_INIT(&objAttrs);
    objAttrs.ParentObject = DevCtx->WdfDevice;
    status = WdfWaitLockCreate(&objAttrs, &DevCtx->Ps2CmdLock);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_DPC_CONFIG_INIT(&dpcConfig, AlpsPacketDpcRoutine);
    dpcConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&objAttrs);
    objAttrs.ParentObject = DevCtx->WdfDevice;
    status = WdfDpcCreate(&dpcConfig, &objAttrs, &DevCtx->PacketDpc);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_DPC_CONFIG_INIT(&dpcConfig, AlpsPs2CmdDpcRoutine);
    dpcConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&objAttrs);
    objAttrs.ParentObject = DevCtx->WdfDevice;
    status = WdfDpcCreate(&dpcConfig, &objAttrs, &DevCtx->Ps2CmdDpc);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_WORKITEM_CONFIG_INIT(&workItemConfig, AlpsInitWorkItemRoutine);
    workItemConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&objAttrs);
    objAttrs.ParentObject = DevCtx->WdfDevice;
    status = WdfWorkItemCreate(&workItemConfig, &objAttrs, &DevCtx->InitWorkItem);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_WORKITEM_CONFIG_INIT(&workItemConfig, AlpsDiagWorkItemRoutine);
    workItemConfig.AutomaticSerialization = FALSE;
    WDF_OBJECT_ATTRIBUTES_INIT(&objAttrs);
    objAttrs.ParentObject = DevCtx->WdfDevice;
    status = WdfWorkItemCreate(&workItemConfig, &objAttrs, &DevCtx->DiagWorkItem);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    WDF_IO_QUEUE_CONFIG_INIT_DEFAULT_QUEUE(&queueConfig, WdfIoQueueDispatchParallel);
    queueConfig.EvtIoInternalDeviceControl = AlpsEvtIoInternalDeviceControl;
    status = WdfIoQueueCreate(DevCtx->WdfDevice, &queueConfig, WDF_NO_OBJECT_ATTRIBUTES, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return STATUS_SUCCESS;
}

VOID
AlpsPs2QueueHardwareInit(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ ULONG DelayMs
    )
{
    if (InterlockedCompareExchange(&DevCtx->InitInProgress, 1, 0) == 0) {
        DevCtx->InitDelayMs = DelayMs;
        WdfWorkItemEnqueue(DevCtx->InitWorkItem);
    }
}

VOID
AlpsInitWorkItemRoutine(
    _In_ WDFWORKITEM WorkItem
    )
{
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(WorkItem);
    PDEVICE_CONTEXT devCtx = GetDeviceContext(device);
    LARGE_INTEGER delay;
    NTSTATUS status = STATUS_UNSUCCESSFUL;
    ULONG attempt;

    if (devCtx->InitDelayMs > 0) {
        delay.QuadPart = -10000LL * (LONGLONG)devCtx->InitDelayMs;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }

    for (attempt = 0; attempt < 8; attempt++) {
        if (InterlockedCompareExchange(&devCtx->DeviceInD0, 0, 0) == 0) {
            status = STATUS_DEVICE_NOT_READY;
            break;
        }

        InterlockedExchange(&devCtx->DiagFailCmd, 0);
        InterlockedExchange(&devCtx->DiagFailStage, 0);
        InterlockedExchange(&devCtx->DiagFirstFailStatus, 0);
        InterlockedExchange(&devCtx->DiagCmdCount, 0);
        InterlockedExchange(&devCtx->DiagCmdLog, 0);
        InterlockedExchange(&devCtx->DiagTraceCount, 0);
        RtlZeroMemory(devCtx->DiagTraceBytes, sizeof(devCtx->DiagTraceBytes));
        RtlZeroMemory(devCtx->DiagTraceStates, sizeof(devCtx->DiagTraceStates));
        InterlockedExchange(&devCtx->DiagCaptureTrace, 1);

        InterlockedIncrement(&devCtx->DiagInitRuns);
        status = AlpsV3IdentifyAndInit(devCtx, AlpsPs2SendCommand);
        InterlockedExchange(&devCtx->DiagCaptureTrace, 0);
        InterlockedExchange(&devCtx->DiagInitStatus, (LONG)status);

        if (NT_SUCCESS(status)) {
            break;
        }

        if (status == STATUS_DEVICE_NOT_READY) {
            if (attempt >= 5) {
                break;
            }
        } else if (status == STATUS_IO_TIMEOUT) {
            if (attempt >= 1) {
                break;
            }
        } else {
            break;
        }

        AlpsLogInfo("ALPS v3 probe attempt %lu got 0x%08X; retrying in 350 ms", attempt + 1, status);
        delay.QuadPart = -10000LL * 350LL;
        KeDelayExecutionThread(KernelMode, FALSE, &delay);
    }

    if (!NT_SUCCESS(status)) {
        AlpsLogErr("ALPS v3 initialization failed (0x%08X); falling back to standard PS/2 mouse", status);
        InterlockedExchange(&devCtx->AlpsState.RawModeActive, 0);
    }

    AlpsQueueDiagUpdate(devCtx);
    InterlockedExchange(&devCtx->InitInProgress, 0);
}

static NTSTATUS
AlpsWriteBufferCompletionRoutine(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PIRP Irp,
    _In_ PVOID Context
    )
{
    PKEVENT event = (PKEVENT)Context;

    UNREFERENCED_PARAMETER(DeviceObject);
    UNREFERENCED_PARAMETER(Irp);

    KeSetEvent(event, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static NTSTATUS
AlpsPs2SendSingleByte(
    _In_ PDEVICE_OBJECT TargetDevice,
    _In_ UCHAR ByteVal
    )
{
    PIRP irp;
    PIO_STACK_LOCATION irpSp;
    KEVENT writeEvent;
    UCHAR localByte = ByteVal;
    NTSTATUS status;

    irp = IoAllocateIrp(TargetDevice->StackSize, FALSE);
    if (irp == NULL) {
        return STATUS_INSUFFICIENT_RESOURCES;
    }

    KeInitializeEvent(&writeEvent, NotificationEvent, FALSE);
    irpSp = IoGetNextIrpStackLocation(irp);
    irpSp->MajorFunction = IRP_MJ_INTERNAL_DEVICE_CONTROL;
    irpSp->Parameters.DeviceIoControl.IoControlCode = IOCTL_INTERNAL_I8042_MOUSE_WRITE_BUFFER;
    irpSp->Parameters.DeviceIoControl.InputBufferLength = 1;
    irpSp->Parameters.DeviceIoControl.Type3InputBuffer = &localByte;

    IoSetCompletionRoutine(irp, AlpsWriteBufferCompletionRoutine, &writeEvent, TRUE, TRUE, TRUE);

    status = IoCallDriver(TargetDevice, irp);
    if (status == STATUS_PENDING) {
        KeWaitForSingleObject(&writeEvent, Executive, KernelMode, FALSE, NULL);
        status = irp->IoStatus.Status;
    }

    IoFreeIrp(irp);
    return status;
}

static VOID
AlpsLogCmdByte(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ UCHAR ByteVal
    )
{
    LONG prev;
    LONG next;
    do {
        prev = InterlockedCompareExchange(&DevCtx->DiagCmdLog, 0, 0);
        next = (LONG)(((ULONG)prev << 8) | (ULONG)ByteVal);
    } while (InterlockedCompareExchange(&DevCtx->DiagCmdLog, next, prev) != prev);
    InterlockedIncrement(&DevCtx->DiagCmdCount);
}

static VOID
AlpsRecordFirstFailure(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ UCHAR Cmd,
    _In_ LONG Stage,
    _In_ NTSTATUS Status
    )
{
    if (InterlockedCompareExchange(&DevCtx->DiagFailCmd, (LONG)Cmd, 0) == 0) {
        InterlockedExchange(&DevCtx->DiagFailStage, Stage);
        InterlockedExchange(&DevCtx->DiagFirstFailStatus, (LONG)Status);
    }
}

NTSTATUS
AlpsPs2SendCommand(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ UCHAR Command,
    _In_opt_ const UCHAR* ParamOut,
    _In_ ULONG ParamOutLen,
    _Out_writes_opt_(ParamInLen) UCHAR* ParamIn,
    _In_ ULONG ParamInLen
    )
{
    NTSTATUS status;
    PDEVICE_OBJECT targetDevice;
    ULONG i;
    LARGE_INTEGER timeout;

    if (ParamOutLen > 4 || ParamInLen > sizeof(DevCtx->Ps2RespBuffer)) {
        return STATUS_INVALID_PARAMETER;
    }

    if (ParamIn != NULL && ParamInLen > 0) {
        RtlZeroMemory(ParamIn, ParamInLen);
    }

    targetDevice = WdfIoTargetWdmGetTargetDeviceObject(DevCtx->LowerTarget);
    if (targetDevice == NULL) {
        return STATUS_INVALID_DEVICE_STATE;
    }

    WdfWaitLockAcquire(DevCtx->Ps2CmdLock, NULL);

    /*
     * Send command byte first (only arm Ps2CmdActive when sending the final
     * byte that triggers ParamInLen response bytes). Sending 1 byte per
     * IOCTL_INTERNAL_I8042_MOUSE_WRITE_BUFFER avoids multi-byte i8042prt stalls.
     */
    if (ParamOutLen == 0) {
        DevCtx->Ps2RespIndex = 0;
        DevCtx->Ps2ExpectedRespCount = ParamInLen;
        RtlZeroMemory(DevCtx->Ps2RespBuffer, sizeof(DevCtx->Ps2RespBuffer));
        KeClearEvent(&DevCtx->Ps2CmdEvent);
        KeMemoryBarrier();
        if (ParamInLen > 0) {
            InterlockedExchange(&DevCtx->WriteAckPending, 1);
            InterlockedExchange(&DevCtx->Ps2CmdActive, 1);
        }
    }

    AlpsLogCmdByte(DevCtx, Command);
    status = AlpsPs2SendSingleByte(targetDevice, Command);
    if (ParamOutLen == 0) {
        InterlockedExchange(&DevCtx->WriteAckPending, 0);
    }
    if (!NT_SUCCESS(status)) {
        InterlockedExchange(&DevCtx->Ps2CmdActive, 0);
        AlpsRecordFirstFailure(DevCtx, Command, 1, status);
        WdfWaitLockRelease(DevCtx->Ps2CmdLock);
        AlpsLogErr("WRITE_BUFFER cmd=0x%02X failed: 0x%08X", Command, status);
        return status;
    }

    for (i = 0; i < ParamOutLen; i++) {
        BOOLEAN isLast = (i + 1 == ParamOutLen);
        if (isLast && ParamInLen > 0) {
            DevCtx->Ps2RespIndex = 0;
            DevCtx->Ps2ExpectedRespCount = ParamInLen;
            RtlZeroMemory(DevCtx->Ps2RespBuffer, sizeof(DevCtx->Ps2RespBuffer));
            KeClearEvent(&DevCtx->Ps2CmdEvent);
            KeMemoryBarrier();
            InterlockedExchange(&DevCtx->WriteAckPending, 1);
            InterlockedExchange(&DevCtx->Ps2CmdActive, 1);
        }

        AlpsLogCmdByte(DevCtx, ParamOut[i]);
        status = AlpsPs2SendSingleByte(targetDevice, ParamOut[i]);
        if (isLast && ParamInLen > 0) {
            InterlockedExchange(&DevCtx->WriteAckPending, 0);
        }
        if (!NT_SUCCESS(status)) {
            InterlockedExchange(&DevCtx->Ps2CmdActive, 0);
            AlpsRecordFirstFailure(DevCtx, Command, 2, status);
            WdfWaitLockRelease(DevCtx->Ps2CmdLock);
            AlpsLogErr("WRITE_BUFFER param=0x%02X (cmd=0x%02X) failed: 0x%08X", ParamOut[i], Command, status);
            return status;
        }
    }

    if (ParamInLen > 0) {
        timeout.QuadPart = -10000LL * ALPS_PS2_CMD_TIMEOUT_MS;
        status = KeWaitForSingleObject(&DevCtx->Ps2CmdEvent, Executive, KernelMode, FALSE, &timeout);
        InterlockedExchange(&DevCtx->Ps2CmdActive, 0);
        InterlockedExchange(&DevCtx->DiagRespIndex, (LONG)DevCtx->Ps2RespIndex);

        if (status == STATUS_TIMEOUT) {
            AlpsRecordFirstFailure(DevCtx, Command, 3, STATUS_IO_TIMEOUT);
            WdfWaitLockRelease(DevCtx->Ps2CmdLock);
            AlpsLogErr("Timeout waiting for %lu response bytes to cmd=0x%02X (got %lu)",
                       ParamInLen, Command, DevCtx->Ps2RespIndex);
            return STATUS_IO_TIMEOUT;
        }

        if (ParamIn != NULL) {
            KeMemoryBarrier();
            RtlCopyMemory(ParamIn, DevCtx->Ps2RespBuffer, ParamInLen);
        }
    }

    WdfWaitLockRelease(DevCtx->Ps2CmdLock);
    return STATUS_SUCCESS;
}

VOID
AlpsEvtIoInternalDeviceControl(
    _In_ WDFQUEUE Queue,
    _In_ WDFREQUEST Request,
    _In_ size_t OutputBufferLength,
    _In_ size_t InputBufferLength,
    _In_ ULONG IoControlCode
    )
{
    WDFDEVICE device = WdfIoQueueGetDevice(Queue);
    PDEVICE_CONTEXT devCtx = GetDeviceContext(device);
    NTSTATUS status = STATUS_SUCCESS;
    WDF_REQUEST_SEND_OPTIONS sendOptions;

    UNREFERENCED_PARAMETER(OutputBufferLength);
    UNREFERENCED_PARAMETER(InputBufferLength);

    switch (IoControlCode) {
    case IOCTL_INTERNAL_MOUSE_CONNECT:
        {
            PCONNECT_DATA connectData = (PCONNECT_DATA)AlpsRetrieveInternalInputBuffer(Request, sizeof(CONNECT_DATA));
            InterlockedIncrement(&devCtx->DiagConnectCount);
            if (connectData == NULL) {
                AlpsQueueDiagUpdate(devCtx);
                WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
                return;
            }

            if (devCtx->UpperConnectData.ClassService == NULL) {
                devCtx->UpperConnectData = *connectData;
            }

            /* Hook MouseClassServiceCallback so we can suppress legacy cursor deltas in raw ALPS mode */
            connectData->ClassDeviceObject = WdfDeviceWdmGetDeviceObject(device);
            connectData->ClassService = (PVOID)AlpsMouseServiceCallback;
            AlpsQueueDiagUpdate(devCtx);
        }
        break;

    case IOCTL_INTERNAL_MOUSE_DISCONNECT:
        InterlockedExchange(&devCtx->AlpsState.RawModeActive, 0);
        RtlZeroMemory(&devCtx->UpperConnectData, sizeof(devCtx->UpperConnectData));
        break;

    case IOCTL_INTERNAL_MOUSE_ENABLE:
        WdfRequestFormatRequestUsingCurrentType(Request);
        WdfRequestSetCompletionRoutine(Request, AlpsEnableMouseCompletionRoutine, devCtx);
        if (!WdfRequestSend(Request, devCtx->LowerTarget, WDF_NO_SEND_OPTIONS)) {
            status = WdfRequestGetStatus(Request);
            WdfRequestComplete(Request, status);
        }
        return;

    case IOCTL_INTERNAL_I8042_HOOK_MOUSE:
        {
            PINTERNAL_I8042_HOOK_MOUSE hookMouse =
                (PINTERNAL_I8042_HOOK_MOUSE)AlpsRetrieveInternalInputBuffer(Request, sizeof(INTERNAL_I8042_HOOK_MOUSE));
            InterlockedIncrement(&devCtx->DiagHookCount);
            if (hookMouse == NULL) {
                AlpsQueueDiagUpdate(devCtx);
                WdfRequestComplete(Request, STATUS_INVALID_PARAMETER);
                return;
            }

            devCtx->UpperContext = hookMouse->Context;
            devCtx->UpperIsrRoutine = hookMouse->IsrRoutine;
            devCtx->IsrWritePort = hookMouse->IsrWritePort;
            devCtx->QueueMousePacket = hookMouse->QueueMousePacket;
            devCtx->CallContext = hookMouse->CallContext;

            hookMouse->Context = devCtx;
            hookMouse->IsrRoutine = AlpsMouseIsrHook;

            WdfRequestFormatRequestUsingCurrentType(Request);
            WdfRequestSetCompletionRoutine(Request, AlpsHookMouseCompletionRoutine, devCtx);
            if (!WdfRequestSend(Request, devCtx->LowerTarget, WDF_NO_SEND_OPTIONS)) {
                status = WdfRequestGetStatus(Request);
                WdfRequestComplete(Request, status);
            }
            return;
        }

    default:
        break;
    }

    WDF_REQUEST_SEND_OPTIONS_INIT(&sendOptions, WDF_REQUEST_SEND_OPTION_SEND_AND_FORGET);
    if (!WdfRequestSend(Request, devCtx->LowerTarget, &sendOptions)) {
        status = WdfRequestGetStatus(Request);
        WdfRequestComplete(Request, status);
    }
}

VOID
AlpsMouseServiceCallback(
    _In_ PDEVICE_OBJECT DeviceObject,
    _In_ PMOUSE_INPUT_DATA InputDataStart,
    _In_ PMOUSE_INPUT_DATA InputDataEnd,
    _Inout_ PULONG InputDataConsumed
    )
{
    WDFDEVICE device = WdfWdmDeviceGetWdfDeviceHandle(DeviceObject);
    PDEVICE_CONTEXT devCtx = GetDeviceContext(device);

    /*
     * Suppress standard mouclass packets once ALPS v3 raw mode is active so
     * Windows does not receive duplicate cursor input alongside VHF PTP reports.
     */
    if (InterlockedCompareExchange(&devCtx->AlpsState.RawModeActive, 0, 0) != 0) {
        *InputDataConsumed = (ULONG)(InputDataEnd - InputDataStart);
        return;
    }

    if (devCtx->UpperConnectData.ClassService != NULL) {
        ((PSERVICE_CALLBACK_ROUTINE)devCtx->UpperConnectData.ClassService)(
            devCtx->UpperConnectData.ClassDeviceObject,
            InputDataStart,
            InputDataEnd,
            InputDataConsumed
        );
    } else {
        *InputDataConsumed = (ULONG)(InputDataEnd - InputDataStart);
    }
}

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
    )
{
    PDEVICE_CONTEXT devCtx = (PDEVICE_CONTEXT)IsrContext;
    UCHAR byteVal = *DataByte;

    InterlockedIncrement(&devCtx->DiagIsrByteCount);
    InterlockedExchange(&devCtx->DiagLastMouseState, (LONG)(*MouseState));

    if (InterlockedCompareExchange(&devCtx->DiagCaptureTrace, 0, 0) != 0) {
        LONG tIdx = InterlockedIncrement(&devCtx->DiagTraceCount) - 1;
        if (tIdx >= 0 && tIdx < 16) {
            devCtx->DiagTraceBytes[tIdx] = byteVal;
            devCtx->DiagTraceStates[tIdx] = (UCHAR)(*MouseState);
        }
    }

    if (devCtx->UpperIsrRoutine != NULL) {
        BOOLEAN upperRet = devCtx->UpperIsrRoutine(
            devCtx->UpperContext,
            CurrentInput,
            CurrentOutput,
            StatusByte,
            DataByte,
            ContinueProcessing,
            MouseState,
            ResetSubState
        );
        if (!(*ContinueProcessing)) {
            return upperRet;
        }
    }

    /* Let i8042prt handle its own command ACKs and mouse resets */
    if (*MouseState == MouseExpectingACK || *MouseState == MouseResetting) {
        if (*MouseState == MouseExpectingACK && byteVal == 0xFA) {
            InterlockedExchange(&devCtx->WriteAckPending, 0);
            if (InterlockedCompareExchange(&devCtx->ActivateRawAfterAck, 0, 1) == 1) {
                devCtx->IsrByteIndex = 0;
                InterlockedExchange(&devCtx->AlpsState.RawModeActive, 1);
            }
        }
        *ContinueProcessing = TRUE;
        return TRUE;
    }

    /* 0. Activate raw ALPS mode atomically when 0xF4 (Enable) receives its 0xFA ACK */
    if (InterlockedCompareExchange(&devCtx->ActivateRawAfterAck, 0, 0) != 0) {
        if (byteVal == 0xFA) {
            InterlockedExchange(&devCtx->ActivateRawAfterAck, 0);
            devCtx->IsrByteIndex = 0;
            InterlockedExchange(&devCtx->AlpsState.RawModeActive, 1);
            *ContinueProcessing = TRUE;
            return TRUE;
        }
    }

    /* 1. Capture PS/2 command response bytes (E6/E7/EC/E9/F2) during init */
    if (InterlockedCompareExchange(&devCtx->Ps2CmdActive, 0, 0) != 0) {
        if (InterlockedCompareExchange(&devCtx->WriteAckPending, 0, 0) != 0) {
            if (byteVal == 0xFA) {
                /* Do not swallow i8042prt's WRITE_BUFFER ACK; capture subsequent response bytes */
                InterlockedExchange(&devCtx->WriteAckPending, 0);
                *ContinueProcessing = TRUE;
                return TRUE;
            }
            if (byteVal == 0xFE || byteVal == 0xFC) {
                *ContinueProcessing = TRUE;
                return TRUE;
            }
        }

        {
            ULONG idx = devCtx->Ps2RespIndex;
            if (idx < devCtx->Ps2ExpectedRespCount && idx < sizeof(devCtx->Ps2RespBuffer)) {
                devCtx->Ps2RespBuffer[idx] = byteVal;
                devCtx->Ps2RespIndex = idx + 1;
            }
        }

        *ContinueProcessing = FALSE;

        if (devCtx->Ps2RespIndex >= devCtx->Ps2ExpectedRespCount) {
            KeMemoryBarrier();
            InterlockedExchange(&devCtx->Ps2CmdActive, 0);
            WdfDpcEnqueue(devCtx->Ps2CmdDpc);
        }
        return TRUE;
    }

    /* 2. If raw ALPS mode is not active yet, pass standard PS/2 bytes to i8042prt */
    if (InterlockedCompareExchange(&devCtx->AlpsState.RawModeActive, 0, 0) == 0) {
        *ContinueProcessing = TRUE;
        return TRUE;
    }

    /* 3. Assemble 6-byte ALPS v3 frames and push to SPSC ring buffer */
    *ContinueProcessing = FALSE;

    if (devCtx->IsrByteIndex == 0) {
        if ((byteVal & ALPS_V3_BYTE0_MASK) != ALPS_V3_BYTE0_VALUE) {
            /* Discard out-of-sync byte until ALPS v3 header arrives */
            return TRUE;
        }
        devCtx->IsrFrame[0] = byteVal;
        devCtx->IsrByteIndex = 1;
    } else {
        /* Bytes 1..5 in ALPS v3 always have bit 7 clear */
        if ((byteVal & 0x80) != 0) {
            if ((byteVal & ALPS_V3_BYTE0_MASK) == ALPS_V3_BYTE0_VALUE) {
                devCtx->IsrFrame[0] = byteVal;
                devCtx->IsrByteIndex = 1;
            } else {
                devCtx->IsrByteIndex = 0;
            }
            return TRUE;
        }

        devCtx->IsrFrame[devCtx->IsrByteIndex++] = byteVal;

        if (devCtx->IsrByteIndex == ALPS_V3_PACKET_SIZE) {
            LONG head = devCtx->PacketRing.Head;
            LONG nextHead = (head + 1) % ALPS_RING_CAPACITY;
            LONG tail = ReadNoFence(&devCtx->PacketRing.Tail);

            devCtx->IsrByteIndex = 0;

            if (nextHead != tail) {
                RtlCopyMemory(devCtx->PacketRing.Frames[head], devCtx->IsrFrame, ALPS_V3_PACKET_SIZE);
                KeMemoryBarrier();
                WriteNoFence(&devCtx->PacketRing.Head, nextHead);
                WdfDpcEnqueue(devCtx->PacketDpc);
            }
        }
    }

    return TRUE;
}

VOID
AlpsPs2CmdDpcRoutine(
    _In_ WDFDPC Dpc
    )
{
    WDFDEVICE device = (WDFDEVICE)WdfDpcGetParentObject(Dpc);
    PDEVICE_CONTEXT devCtx = GetDeviceContext(device);

    KeSetEvent(&devCtx->Ps2CmdEvent, IO_NO_INCREMENT, FALSE);
}

VOID
AlpsPacketDpcRoutine(
    _In_ WDFDPC Dpc
    )
{
    WDFDEVICE device = (WDFDEVICE)WdfDpcGetParentObject(Dpc);
    PDEVICE_CONTEXT devCtx = GetDeviceContext(device);
    UCHAR packet[ALPS_V3_PACKET_SIZE];
    PTP_INPUT_REPORT ptpReport;

    for (;;) {
        BOOLEAN havePacket = FALSE;
        BOOLEAN shouldSubmit = FALSE;
        BOOLEAN hasMouseReport = FALSE;
        PTP_MOUSE_REPORT mouseReport;
        UCHAR selectiveFlags;

        KeAcquireSpinLockAtDpcLevel(&devCtx->RingLock);
        {
            LONG tail = devCtx->PacketRing.Tail;
            LONG head = ReadNoFence(&devCtx->PacketRing.Head);
            KeMemoryBarrier();

            if (tail != head) {
                RtlCopyMemory(packet, devCtx->PacketRing.Frames[tail], ALPS_V3_PACKET_SIZE);
                KeMemoryBarrier();
                WriteNoFence(&devCtx->PacketRing.Tail, (tail + 1) % ALPS_RING_CAPACITY);
                havePacket = TRUE;
            }
        }
        KeReleaseSpinLockFromDpcLevel(&devCtx->RingLock);

        if (!havePacket) {
            break;
        }

        if (InterlockedCompareExchange(&devCtx->AlpsState.RawModeActive, 0, 0) == 0) {
            continue;
        }

        {
            LONG pktCnt = InterlockedIncrement(&devCtx->DiagPacketCount);
            LONG p03 = ((LONG)packet[0] << 24) | ((LONG)packet[1] << 16) | ((LONG)packet[2] << 8) | (LONG)packet[3];
            LONG p45 = ((LONG)packet[4] << 8) | (LONG)packet[5];
            InterlockedExchange(&devCtx->DiagLastPkt03, p03);
            InterlockedExchange(&devCtx->DiagLastPkt45, p45);
            if (pktCnt == 1 || (pktCnt % 50) == 0) {
                AlpsQueueDiagUpdate(devCtx);
            }
        }

        selectiveFlags = (UCHAR)InterlockedCompareExchange(&devCtx->SelectiveReporting, 0, 0);

        KeAcquireSpinLockAtDpcLevel(&devCtx->StateLock);
        shouldSubmit = AlpsV3ProcessPacket(devCtx, packet, selectiveFlags, &ptpReport, &mouseReport, &hasMouseReport);
        KeReleaseSpinLockFromDpcLevel(&devCtx->StateLock);

        if (shouldSubmit) {
            AlpsSubmitPtpReport(devCtx, &ptpReport);
        }
        if (hasMouseReport) {
            AlpsSubmitMouseReport(devCtx, &mouseReport);
        }
    }
}
