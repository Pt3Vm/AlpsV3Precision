#include "Driver.h"

#ifdef ALLOC_PRAGMA
#pragma alloc_text(INIT, DriverEntry)
#pragma alloc_text(PAGE, AlpsEvtDriverDeviceAdd)
#pragma alloc_text(PAGE, AlpsEvtDevicePrepareHardware)
#pragma alloc_text(PAGE, AlpsEvtDeviceReleaseHardware)
#pragma alloc_text(PAGE, AlpsEvtDeviceD0Entry)
#pragma alloc_text(PAGE, AlpsEvtDeviceD0Exit)
#endif

static VOID
AlpsVhfEvtGetFeature(
    _In_ PVOID VhfClientContext,
    _In_ VHFOPERATIONHANDLE VhfOperationHandle,
    _In_opt_ PVOID VhfOperationContext,
    _Inout_ PHID_XFER_PACKET HidTransferPacket
    )
{
    PDEVICE_CONTEXT devCtx = (PDEVICE_CONTEXT)VhfClientContext;
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(VhfOperationContext);

    if (devCtx == NULL || HidTransferPacket == NULL || HidTransferPacket->reportBuffer == NULL) {
        VhfAsyncOperationComplete(VhfOperationHandle, STATUS_INVALID_PARAMETER);
        return;
    }

    switch (HidTransferPacket->reportId) {
    case PTP_REPORT_ID_DEVICE_CAPS:
        if (HidTransferPacket->reportBufferLen < sizeof(PTP_DEVICE_CAPS_REPORT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PPTP_DEVICE_CAPS_REPORT caps = (PPTP_DEVICE_CAPS_REPORT)HidTransferPacket->reportBuffer;
            caps->ReportId = PTP_REPORT_ID_DEVICE_CAPS;
            caps->Capabilities = (UCHAR)((PTP_BUTTON_TYPE_DISCRETE << 4) | (PTP_MAX_CONTACTS & 0x0F));
            HidTransferPacket->reportBufferLen = sizeof(PTP_DEVICE_CAPS_REPORT);
        }
        break;

    case PTP_REPORT_ID_INPUT_MODE:
        if (HidTransferPacket->reportBufferLen < sizeof(PTP_INPUT_MODE_REPORT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PPTP_INPUT_MODE_REPORT mode = (PPTP_INPUT_MODE_REPORT)HidTransferPacket->reportBuffer;
            mode->ReportId = PTP_REPORT_ID_INPUT_MODE;
            mode->InputMode = (UCHAR)InterlockedCompareExchange(&devCtx->InputMode, 0, 0);
            HidTransferPacket->reportBufferLen = sizeof(PTP_INPUT_MODE_REPORT);
        }
        break;

    case PTP_REPORT_ID_SELECTIVE_REPORT:
        if (HidTransferPacket->reportBufferLen < sizeof(PTP_SELECTIVE_REPORTING_REPORT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PPTP_SELECTIVE_REPORTING_REPORT sel = (PPTP_SELECTIVE_REPORTING_REPORT)HidTransferPacket->reportBuffer;
            sel->ReportId = PTP_REPORT_ID_SELECTIVE_REPORT;
            sel->Flags = (UCHAR)InterlockedCompareExchange(&devCtx->SelectiveReporting, 0, 0);
            HidTransferPacket->reportBufferLen = sizeof(PTP_SELECTIVE_REPORTING_REPORT);
        }
        break;

    case PTP_REPORT_ID_THQA_CERT:
        if (HidTransferPacket->reportBufferLen < sizeof(PTP_THQA_CERT_REPORT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            PPTP_THQA_CERT_REPORT thqa = (PPTP_THQA_CERT_REPORT)HidTransferPacket->reportBuffer;
            thqa->ReportId = PTP_REPORT_ID_THQA_CERT;
            RtlCopyMemory(thqa->Blob, g_PtpDefaultThqaBlob, sizeof(thqa->Blob));
            HidTransferPacket->reportBufferLen = sizeof(PTP_THQA_CERT_REPORT);
        }
        break;

    default:
        AlpsLogErr("GetFeature: unsupported reportId=0x%02X", HidTransferPacket->reportId);
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    VhfAsyncOperationComplete(VhfOperationHandle, status);
}

static VOID
AlpsVhfEvtSetFeature(
    _In_ PVOID VhfClientContext,
    _In_ VHFOPERATIONHANDLE VhfOperationHandle,
    _In_opt_ PVOID VhfOperationContext,
    _In_ PHID_XFER_PACKET HidTransferPacket
    )
{
    PDEVICE_CONTEXT devCtx = (PDEVICE_CONTEXT)VhfClientContext;
    NTSTATUS status = STATUS_SUCCESS;

    UNREFERENCED_PARAMETER(VhfOperationContext);

    if (devCtx == NULL || HidTransferPacket == NULL || HidTransferPacket->reportBuffer == NULL) {
        VhfAsyncOperationComplete(VhfOperationHandle, STATUS_INVALID_PARAMETER);
        return;
    }

    switch (HidTransferPacket->reportId) {
    case PTP_REPORT_ID_INPUT_MODE:
        if (HidTransferPacket->reportBufferLen < sizeof(PTP_INPUT_MODE_REPORT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            UCHAR newMode = HidTransferPacket->reportBuffer[1];
            InterlockedExchange(&devCtx->InputMode, (LONG)newMode);
            AlpsLogInfo("VHF SetFeature InputMode = 0x%02X", newMode);
            AlpsQueueDiagUpdate(devCtx);
        }
        break;

    case PTP_REPORT_ID_SELECTIVE_REPORT:
        if (HidTransferPacket->reportBufferLen < sizeof(PTP_SELECTIVE_REPORTING_REPORT)) {
            status = STATUS_BUFFER_TOO_SMALL;
            break;
        }
        {
            UCHAR newFlags = HidTransferPacket->reportBuffer[1] & PTP_SELECTIVE_DEFAULT;
            InterlockedExchange(&devCtx->SelectiveReporting, (LONG)newFlags);
            AlpsLogInfo("VHF SetFeature SelectiveReporting = 0x%02X", newFlags);
            AlpsQueueDiagUpdate(devCtx);
        }
        break;

    default:
        AlpsLogErr("SetFeature: unsupported reportId=0x%02X", HidTransferPacket->reportId);
        status = STATUS_INVALID_PARAMETER;
        break;
    }

    VhfAsyncOperationComplete(VhfOperationHandle, status);
}

static NTSTATUS
AlpsSubmitHidReport(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ UCHAR ReportId,
    _In_reads_bytes_(BufferLen) PVOID Buffer,
    _In_ ULONG BufferLen
    )
{
    HID_XFER_PACKET xferPacket;
    NTSTATUS status;

    if (DevCtx->VhfHandle == NULL || !DevCtx->VhfStarted) {
        return STATUS_DEVICE_NOT_READY;
    }

    xferPacket.reportBuffer = (PUCHAR)Buffer;
    xferPacket.reportBufferLen = BufferLen;
    xferPacket.reportId = ReportId;

    status = VhfReadReportSubmit(DevCtx->VhfHandle, &xferPacket);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("VhfReadReportSubmit(id=%u) failed: 0x%08X", ReportId, status);
    }
    return status;
}

VOID
AlpsSubmitPtpReport(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ const PTP_INPUT_REPORT* Report
    )
{
    NTSTATUS status;

    if (InterlockedCompareExchange(&DevCtx->InputMode, 0, 0) != PTP_INPUT_MODE_TOUCHPAD) {
        return;
    }

    status = AlpsSubmitHidReport(DevCtx, PTP_REPORT_ID_INPUT, (PVOID)Report, sizeof(PTP_INPUT_REPORT));
    if (NT_SUCCESS(status)) {
        LONG cnt = InterlockedIncrement(&DevCtx->DiagPtpReportCount);
        if (cnt == 1 || (cnt % 50) == 0) {
            AlpsQueueDiagUpdate(DevCtx);
        }
    }
}

VOID
AlpsSubmitMouseReport(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ const PTP_MOUSE_REPORT* Report
    )
{
    (void)AlpsSubmitHidReport(DevCtx, PTP_REPORT_ID_MOUSE, (PVOID)Report, sizeof(PTP_MOUSE_REPORT));
}

VOID
AlpsQueueDiagUpdate(
    _In_ PDEVICE_CONTEXT DevCtx
    )
{
    if (DevCtx->DiagWorkItem != NULL) {
        WdfWorkItemEnqueue(DevCtx->DiagWorkItem);
    }
}

static VOID
WriteDiagDword(
    _In_ WDFKEY Key,
    _In_ PCWSTR Name,
    _In_ ULONG Value
    )
{
    UNICODE_STRING valName;
    RtlInitUnicodeString(&valName, Name);
    WdfRegistryAssignULong(Key, &valName, Value);
}

VOID
AlpsDiagWorkItemRoutine(
    _In_ WDFWORKITEM WorkItem
    )
{
    WDFDEVICE device = (WDFDEVICE)WdfWorkItemGetParentObject(WorkItem);
    PDEVICE_CONTEXT devCtx = GetDeviceContext(device);
    WDFKEY key = NULL;
    NTSTATUS status;
    ULONG e6, e7, ec;

    status = WdfDriverOpenParametersRegistryKey(
        WdfGetDriver(),
        KEY_SET_VALUE | KEY_CREATE_SUB_KEY,
        WDF_NO_OBJECT_ATTRIBUTES,
        &key
    );
    if (!NT_SUCCESS(status)) {
        return;
    }

    e6 = ((ULONG)devCtx->AlpsState.E6Report[0] << 16) |
         ((ULONG)devCtx->AlpsState.E6Report[1] << 8) |
         ((ULONG)devCtx->AlpsState.E6Report[2]);
    e7 = ((ULONG)devCtx->AlpsState.E7Report[0] << 16) |
         ((ULONG)devCtx->AlpsState.E7Report[1] << 8) |
         ((ULONG)devCtx->AlpsState.E7Report[2]);
    ec = ((ULONG)devCtx->AlpsState.EcReport[0] << 16) |
         ((ULONG)devCtx->AlpsState.EcReport[1] << 8) |
         ((ULONG)devCtx->AlpsState.EcReport[2]);

    WriteDiagDword(key, L"VhfStarted", devCtx->VhfStarted ? 1UL : 0UL);
    WriteDiagDword(key, L"InputMode", (ULONG)InterlockedCompareExchange(&devCtx->InputMode, 0, 0));
    WriteDiagDword(key, L"SelectiveReporting", (ULONG)InterlockedCompareExchange(&devCtx->SelectiveReporting, 0, 0));
    WriteDiagDword(key, L"ConnectCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagConnectCount, 0, 0));
    WriteDiagDword(key, L"HookCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagHookCount, 0, 0));
    WriteDiagDword(key, L"HookInstalled", (ULONG)InterlockedCompareExchange(&devCtx->HookInstalled, 0, 0));
    WriteDiagDword(key, L"InitRuns", (ULONG)InterlockedCompareExchange(&devCtx->DiagInitRuns, 0, 0));
    WriteDiagDword(key, L"InitStatus", (ULONG)InterlockedCompareExchange(&devCtx->DiagInitStatus, 0, 0));
    WriteDiagDword(key, L"FailStep", (ULONG)InterlockedCompareExchange(&devCtx->DiagFailStep, 0, 0));
    WriteDiagDword(key, L"FailCmd", (ULONG)InterlockedCompareExchange(&devCtx->DiagFailCmd, 0, 0));
    WriteDiagDword(key, L"FailStage", (ULONG)InterlockedCompareExchange(&devCtx->DiagFailStage, 0, 0));
    WriteDiagDword(key, L"FirstFailStatus", (ULONG)InterlockedCompareExchange(&devCtx->DiagFirstFailStatus, 0, 0));
    WriteDiagDword(key, L"CmdCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagCmdCount, 0, 0));
    WriteDiagDword(key, L"CmdLog", (ULONG)InterlockedCompareExchange(&devCtx->DiagCmdLog, 0, 0));
    WriteDiagDword(key, L"RespIndex", (ULONG)InterlockedCompareExchange(&devCtx->DiagRespIndex, 0, 0));
    WriteDiagDword(key, L"LastMouseState", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastMouseState, 0, 0));
    WriteDiagDword(key, L"TraceCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagTraceCount, 0, 0));
    {
        ULONG b0 = ((ULONG)devCtx->DiagTraceBytes[0] << 24) | ((ULONG)devCtx->DiagTraceBytes[1] << 16) |
                   ((ULONG)devCtx->DiagTraceBytes[2] << 8)  | (ULONG)devCtx->DiagTraceBytes[3];
        ULONG b1 = ((ULONG)devCtx->DiagTraceBytes[4] << 24) | ((ULONG)devCtx->DiagTraceBytes[5] << 16) |
                   ((ULONG)devCtx->DiagTraceBytes[6] << 8)  | (ULONG)devCtx->DiagTraceBytes[7];
        ULONG b2 = ((ULONG)devCtx->DiagTraceBytes[8] << 24) | ((ULONG)devCtx->DiagTraceBytes[9] << 16) |
                   ((ULONG)devCtx->DiagTraceBytes[10] << 8) | (ULONG)devCtx->DiagTraceBytes[11];
        ULONG b3 = ((ULONG)devCtx->DiagTraceBytes[12] << 24) | ((ULONG)devCtx->DiagTraceBytes[13] << 16) |
                   ((ULONG)devCtx->DiagTraceBytes[14] << 8)  | (ULONG)devCtx->DiagTraceBytes[15];
        ULONG s0 = ((ULONG)devCtx->DiagTraceStates[0] << 24) | ((ULONG)devCtx->DiagTraceStates[1] << 16) |
                   ((ULONG)devCtx->DiagTraceStates[2] << 8)  | (ULONG)devCtx->DiagTraceStates[3];
        ULONG s1 = ((ULONG)devCtx->DiagTraceStates[4] << 24) | ((ULONG)devCtx->DiagTraceStates[5] << 16) |
                   ((ULONG)devCtx->DiagTraceStates[6] << 8)  | (ULONG)devCtx->DiagTraceStates[7];
        ULONG s2 = ((ULONG)devCtx->DiagTraceStates[8] << 24) | ((ULONG)devCtx->DiagTraceStates[9] << 16) |
                   ((ULONG)devCtx->DiagTraceStates[10] << 8) | (ULONG)devCtx->DiagTraceStates[11];
        ULONG s3 = ((ULONG)devCtx->DiagTraceStates[12] << 24) | ((ULONG)devCtx->DiagTraceStates[13] << 16) |
                   ((ULONG)devCtx->DiagTraceStates[14] << 8)  | (ULONG)devCtx->DiagTraceStates[15];
        WriteDiagDword(key, L"TraceBytes0", b0);
        WriteDiagDword(key, L"TraceBytes1", b1);
        WriteDiagDword(key, L"TraceBytes2", b2);
        WriteDiagDword(key, L"TraceBytes3", b3);
        WriteDiagDword(key, L"TraceStates0", s0);
        WriteDiagDword(key, L"TraceStates1", s1);
        WriteDiagDword(key, L"TraceStates2", s2);
        WriteDiagDword(key, L"TraceStates3", s3);
    }
    WriteDiagDword(key, L"RawModeActive", (ULONG)InterlockedCompareExchange(&devCtx->AlpsState.RawModeActive, 0, 0));
    WriteDiagDword(key, L"IsrByteCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagIsrByteCount, 0, 0));
    WriteDiagDword(key, L"PacketCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagPacketCount, 0, 0));
    WriteDiagDword(key, L"PtpReportCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagPtpReportCount, 0, 0));
    WriteDiagDword(key, L"E6Report", e6);
    WriteDiagDword(key, L"E7Report", e7);
    WriteDiagDword(key, L"EcReport", ec);
    WriteDiagDword(key, L"LastPkt03", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastPkt03, 0, 0));
    WriteDiagDword(key, L"LastPkt45", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastPkt45, 0, 0));
    WriteDiagDword(key, L"MinX", (ULONG)InterlockedCompareExchange(&devCtx->DiagMinX, 0, 0));
    WriteDiagDword(key, L"MaxX", (ULONG)InterlockedCompareExchange(&devCtx->DiagMaxX, 0, 0));
    WriteDiagDword(key, L"MinY", (ULONG)InterlockedCompareExchange(&devCtx->DiagMinY, 0, 0));
    WriteDiagDword(key, L"MaxY", (ULONG)InterlockedCompareExchange(&devCtx->DiagMaxY, 0, 0));
    WriteDiagDword(key, L"BtnPressCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagBtnPressCount, 0, 0));
    WriteDiagDword(key, L"BtnRelCount", (ULONG)InterlockedCompareExchange(&devCtx->DiagBtnRelCount, 0, 0));
    WriteDiagDword(key, L"LastBtnPressPkt03", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastBtnPressPkt03, 0, 0));
    WriteDiagDword(key, L"LastBtnPressPkt45", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastBtnPressPkt45, 0, 0));
    WriteDiagDword(key, L"LastBtnRelPkt03", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastBtnRelPkt03, 0, 0));
    WriteDiagDword(key, L"LastBtnRelPkt45", (ULONG)InterlockedCompareExchange(&devCtx->DiagLastBtnRelPkt45, 0, 0));

    WdfRegistryClose(key);
}

NTSTATUS
DriverEntry(
    _In_ PDRIVER_OBJECT DriverObject,
    _In_ PUNICODE_STRING RegistryPath
    )
{
    WDF_DRIVER_CONFIG config;
    NTSTATUS status;

    AlpsLogInfo("DriverEntry");

    WDF_DRIVER_CONFIG_INIT(&config, AlpsEvtDriverDeviceAdd);
    status = WdfDriverCreate(DriverObject, RegistryPath, WDF_NO_OBJECT_ATTRIBUTES, &config, WDF_NO_HANDLE);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("WdfDriverCreate failed: 0x%08X", status);
    }

    return status;
}

NTSTATUS
AlpsEvtDriverDeviceAdd(
    _In_ WDFDRIVER Driver,
    _Inout_ PWDFDEVICE_INIT DeviceInit
    )
{
    NTSTATUS status;
    WDF_PNPPOWER_EVENT_CALLBACKS pnpPowerCallbacks;
    WDF_OBJECT_ATTRIBUTES devAttributes;
    WDFDEVICE device;
    PDEVICE_CONTEXT devCtx;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(Driver);

    WdfFdoInitSetFilter(DeviceInit);
    WdfDeviceInitSetDeviceType(DeviceInit, FILE_DEVICE_MOUSE);

    WDF_PNPPOWER_EVENT_CALLBACKS_INIT(&pnpPowerCallbacks);
    pnpPowerCallbacks.EvtDevicePrepareHardware = AlpsEvtDevicePrepareHardware;
    pnpPowerCallbacks.EvtDeviceReleaseHardware = AlpsEvtDeviceReleaseHardware;
    pnpPowerCallbacks.EvtDeviceD0Entry = AlpsEvtDeviceD0Entry;
    pnpPowerCallbacks.EvtDeviceD0Exit = AlpsEvtDeviceD0Exit;
    WdfDeviceInitSetPnpPowerEventCallbacks(DeviceInit, &pnpPowerCallbacks);

    WDF_OBJECT_ATTRIBUTES_INIT_CONTEXT_TYPE(&devAttributes, DEVICE_CONTEXT);
    status = WdfDeviceCreate(&DeviceInit, &devAttributes, &device);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("WdfDeviceCreate failed: 0x%08X", status);
        return status;
    }

    devCtx = GetDeviceContext(device);
    RtlZeroMemory(devCtx, sizeof(*devCtx));
    devCtx->WdfDevice = device;
    devCtx->LowerTarget = WdfDeviceGetIoTarget(device);
    devCtx->InputMode = PTP_INPUT_MODE_MOUSE;
    devCtx->SelectiveReporting = PTP_SELECTIVE_DEFAULT;
    devCtx->DiagMinX = 0x7FFFFFFF;
    devCtx->DiagMinY = 0x7FFFFFFF;
    AlpsV3ResetState(&devCtx->AlpsState);

    status = AlpsPs2FilterInitialize(devCtx);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("AlpsPs2FilterInitialize failed: 0x%08X", status);
        return status;
    }

    return STATUS_SUCCESS;
}

NTSTATUS
AlpsEvtDevicePrepareHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesRaw,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PDEVICE_CONTEXT devCtx = GetDeviceContext(Device);
    VHF_CONFIG vhfConfig;
    NTSTATUS status;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(ResourcesRaw);
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    if (devCtx->VhfHandle == NULL) {
        VHF_CONFIG_INIT(
            &vhfConfig,
            WdfDeviceWdmGetDeviceObject(Device),
            (USHORT)sizeof(g_PtpHidReportDescriptor),
            (PUCHAR)g_PtpHidReportDescriptor
        );

        vhfConfig.VhfClientContext = devCtx;
        vhfConfig.VendorID = 0x044E;    /* ALPS Electric */
        vhfConfig.ProductID = 0x0501;   /* SNYALP0501 */
        vhfConfig.VersionNumber = 0x0300;
        vhfConfig.EvtVhfAsyncOperationGetFeature = AlpsVhfEvtGetFeature;
        vhfConfig.EvtVhfAsyncOperationSetFeature = AlpsVhfEvtSetFeature;

        status = VhfCreate(&vhfConfig, &devCtx->VhfHandle);
        if (!NT_SUCCESS(status)) {
            AlpsLogErr("VhfCreate failed: 0x%08X (ensure vhf.sys is attached below AlpsPtpBridge)", status);
            return status;
        }

        status = VhfStart(devCtx->VhfHandle);
        if (!NT_SUCCESS(status)) {
            AlpsLogErr("VhfStart failed: 0x%08X", status);
            VhfDelete(devCtx->VhfHandle, TRUE);
            devCtx->VhfHandle = NULL;
            return status;
        }

        devCtx->VhfStarted = TRUE;
        AlpsLogInfo("VHF Precision Touchpad device created and started");
        AlpsQueueDiagUpdate(devCtx);
    }

    return STATUS_SUCCESS;
}

NTSTATUS
AlpsEvtDeviceReleaseHardware(
    _In_ WDFDEVICE Device,
    _In_ WDFCMRESLIST ResourcesTranslated
    )
{
    PDEVICE_CONTEXT devCtx = GetDeviceContext(Device);

    PAGED_CODE();
    UNREFERENCED_PARAMETER(ResourcesTranslated);

    InterlockedExchange(&devCtx->AlpsState.RawModeActive, 0);

    if (devCtx->VhfHandle != NULL) {
        VhfDelete(devCtx->VhfHandle, TRUE);
        devCtx->VhfHandle = NULL;
        devCtx->VhfStarted = FALSE;
        AlpsLogInfo("VHF Precision Touchpad device deleted");
    }

    return STATUS_SUCCESS;
}

NTSTATUS
AlpsEvtDeviceD0Entry(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE PreviousState
    )
{
    PDEVICE_CONTEXT devCtx = GetDeviceContext(Device);

    PAGED_CODE();
    UNREFERENCED_PARAMETER(PreviousState);

    AlpsLogInfo("EvtDeviceD0Entry (PreviousState=%d)", PreviousState);
    InterlockedExchange(&devCtx->DeviceInD0, 1);

    if (devCtx->VhfHandle != NULL && !devCtx->VhfStarted) {
        NTSTATUS status = VhfStart(devCtx->VhfHandle);
        if (!NT_SUCCESS(status)) {
            AlpsLogErr("VhfStart on D0Entry failed: 0x%08X", status);
            return status;
        }
        devCtx->VhfStarted = TRUE;
    }

    /*
     * On both initial D0 (i8042prt connects its mouse interrupt in D0) and
     * resume from S3/Dx sleep (PreviousState != WdfPowerDeviceD3Final),
     * schedule ALPS v3 hardware initialization once HookInstalled is set.
     */
    if (InterlockedCompareExchange(&devCtx->HookInstalled, 0, 0) != 0) {
        InterlockedExchange(&devCtx->AlpsState.RawModeActive, 0);
        devCtx->IsrByteIndex = 0;
        AlpsPs2QueueHardwareInit(devCtx, 350);
    }

    AlpsQueueDiagUpdate(devCtx);
    return STATUS_SUCCESS;
}

NTSTATUS
AlpsEvtDeviceD0Exit(
    _In_ WDFDEVICE Device,
    _In_ WDF_POWER_DEVICE_STATE TargetState
    )
{
    PDEVICE_CONTEXT devCtx = GetDeviceContext(Device);
    KIRQL oldIrql;

    PAGED_CODE();
    UNREFERENCED_PARAMETER(TargetState);

    AlpsLogInfo("EvtDeviceD0Exit (TargetState=%d)", TargetState);
    InterlockedExchange(&devCtx->DeviceInD0, 0);

    InterlockedExchange(&devCtx->AlpsState.RawModeActive, 0);

    KeAcquireSpinLock(&devCtx->StateLock, &oldIrql);
    AlpsV3ResetState(&devCtx->AlpsState);
    KeReleaseSpinLock(&devCtx->StateLock, oldIrql);

    devCtx->IsrByteIndex = 0;
    return STATUS_SUCCESS;
}
