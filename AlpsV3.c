#include "Driver.h"

typedef struct _ALPS_NIBBLE_CMD {
    UCHAR Command;
    UCHAR Data;
    UCHAR HasData;
    UCHAR RespLen;
} ALPS_NIBBLE_CMD;

/*
 * ALPS v3 command-mode nibble table (from Linux drivers/input/mouse/alps.c).
 * Nibble 0xA uses PS/2 command 0xF2 (Get ID) which returns 1 response byte.
 */
static const ALPS_NIBBLE_CMD g_AlpsV3NibbleCommands[16] = {
    { PS2_CMD_SETPOLL,      0x00, 0, 0 },   /* 0 */
    { PS2_CMD_RESET_DIS,    0x00, 0, 0 },   /* 1 */
    { PS2_CMD_SETSCALE21,   0x00, 0, 0 },   /* 2 */
    { PS2_CMD_SETRATE,      0x0A, 1, 0 },   /* 3 */
    { PS2_CMD_SETRATE,      0x14, 1, 0 },   /* 4 */
    { PS2_CMD_SETRATE,      0x28, 1, 0 },   /* 5 */
    { PS2_CMD_SETRATE,      0x3C, 1, 0 },   /* 6 */
    { PS2_CMD_SETRATE,      0x50, 1, 0 },   /* 7 */
    { PS2_CMD_SETRATE,      0x64, 1, 0 },   /* 8 */
    { PS2_CMD_SETRATE,      0xC8, 1, 0 },   /* 9 */
    { PS2_CMD_NIBBLE_10,    0x00, 0, 1 },   /* A */
    { PS2_CMD_SETRES,       0x00, 1, 0 },   /* B */
    { PS2_CMD_SETRES,       0x01, 1, 0 },   /* C */
    { PS2_CMD_SETRES,       0x02, 1, 0 },   /* D */
    { PS2_CMD_SETRES,       0x03, 1, 0 },   /* E */
    { PS2_CMD_SETSCALE11,   0x00, 0, 0 },   /* F */
};

static LONG
ClampLong(
    _In_ LONG Val,
    _In_ LONG MinVal,
    _In_ LONG MaxVal
    )
{
    if (Val < MinVal) {
        return MinVal;
    }
    if (Val > MaxVal) {
        return MaxVal;
    }
    return Val;
}

static LONG
AbsDiffLong(
    _In_ LONG A,
    _In_ LONG B
    )
{
    return (A >= B) ? (A - B) : (B - A);
}

static BOOLEAN
AlpsCheckValidFirmwareId(
    _In_reads_bytes_(3) const UCHAR Id[3]
    )
{
    if (Id[0] == 0x73) {
        return TRUE;
    }

    if (Id[0] == 0x88 &&
        (Id[1] == 0x07 ||
         Id[1] == 0x08 ||
         (Id[1] & 0xF0) == 0xB0 ||
         (Id[1] & 0xF0) == 0xC0)) {
        return TRUE;
    }

    return FALSE;
}

static NTSTATUS
AlpsRptCmd(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ UCHAR InitCommand,
    _In_ UCHAR RepeatedCommand,
    _Out_writes_bytes_(3) UCHAR Param[3]
    )
{
    NTSTATUS status;
    UCHAR zero = 0;
    ULONG i;

    RtlZeroMemory(Param, 3);

    if (InitCommand != 0) {
        status = SendCommand(DevCtx, InitCommand, &zero, 1, NULL, 0);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    for (i = 0; i < 3; i++) {
        status = SendCommand(DevCtx, RepeatedCommand, NULL, 0, NULL, 0);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    return SendCommand(DevCtx, PS2_CMD_GETINFO, NULL, 0, Param, 3);
}

static NTSTATUS
AlpsEnterCommandMode(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand
    )
{
    UCHAR param[3];
    NTSTATUS status;

    status = AlpsRptCmd(DevCtx, SendCommand, 0, PS2_CMD_RESET_WRAP, param);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("Failed to enter ALPS command mode (0x%08X)", status);
        return status;
    }

    if (!AlpsCheckValidFirmwareId(param)) {
        AlpsLogErr("Invalid firmware ID entering command mode: %02X %02X %02X",
                   param[0], param[1], param[2]);
        return STATUS_DEVICE_DATA_ERROR;
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
AlpsExitCommandMode(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand
    )
{
    return SendCommand(DevCtx, PS2_CMD_SETSTREAM, NULL, 0, NULL, 0);
}

static NTSTATUS
AlpsCommandModeSendNibble(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ UCHAR Nibble
    )
{
    const ALPS_NIBBLE_CMD* entry;
    UCHAR dummy[4] = { 0 };

    if (Nibble > 0x0F) {
        return STATUS_INVALID_PARAMETER;
    }

    entry = &g_AlpsV3NibbleCommands[Nibble];
    return SendCommand(
        DevCtx,
        entry->Command,
        entry->HasData ? &entry->Data : NULL,
        entry->HasData ? 1 : 0,
        entry->RespLen ? dummy : NULL,
        entry->RespLen
    );
}

static NTSTATUS
AlpsCommandModeSetAddr(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ USHORT Addr
    )
{
    NTSTATUS status;
    LONG shift;

    status = SendCommand(DevCtx, PS2_CMD_RESET_WRAP, NULL, 0, NULL, 0);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    for (shift = 12; shift >= 0; shift -= 4) {
        UCHAR nibble = (UCHAR)((Addr >> shift) & 0x0F);
        status = AlpsCommandModeSendNibble(DevCtx, SendCommand, nibble);
        if (!NT_SUCCESS(status)) {
            return status;
        }
    }

    return STATUS_SUCCESS;
}

static NTSTATUS
AlpsCommandModeReadRegDirect(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ USHORT ExpectedAddr,
    _Out_ PUCHAR Value
    )
{
    UCHAR param[3];
    NTSTATUS status;
    USHORT actualAddr;

    *Value = 0;

    status = SendCommand(DevCtx, PS2_CMD_GETINFO, NULL, 0, param, 3);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    actualAddr = (USHORT)(((USHORT)param[0] << 8) | param[1]);
    if (actualAddr != ExpectedAddr) {
        AlpsLogErr("Register read address mismatch: expected 0x%04X, got 0x%04X (val=0x%02X)",
                   ExpectedAddr, actualAddr, param[2]);
        return STATUS_DEVICE_DATA_ERROR;
    }

    *Value = param[2];
    return STATUS_SUCCESS;
}

static NTSTATUS
AlpsCommandModeReadReg(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ USHORT Addr,
    _Out_ PUCHAR Value
    )
{
    NTSTATUS status;

    status = AlpsCommandModeSetAddr(DevCtx, SendCommand, Addr);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return AlpsCommandModeReadRegDirect(DevCtx, SendCommand, Addr, Value);
}

static NTSTATUS
AlpsCommandModeWriteRegDirect(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ UCHAR Value
    )
{
    NTSTATUS status;

    status = AlpsCommandModeSendNibble(DevCtx, SendCommand, (Value >> 4) & 0x0F);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return AlpsCommandModeSendNibble(DevCtx, SendCommand, Value & 0x0F);
}

static NTSTATUS
AlpsCommandModeWriteReg(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand,
    _In_ USHORT Addr,
    _In_ UCHAR Value
    )
{
    NTSTATUS status;

    status = AlpsCommandModeSetAddr(DevCtx, SendCommand, Addr);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    return AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, Value);
}

static NTSTATUS
AlpsAbsoluteModeV3(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand
    )
{
    NTSTATUS status;
    UCHAR regVal = 0;

    status = AlpsCommandModeReadReg(DevCtx, SendCommand, ALPS_REG_BASE_PINNACLE + 0x0004, &regVal);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    regVal |= 0x06;
    return AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, regVal);
}

static NTSTATUS
AlpsSetupTrackstickV3IfPresent(
    _In_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand
    )
{
    NTSTATUS status;
    UCHAR regVal = 0;
    UCHAR param[3] = { 0 };

    status = AlpsEnterCommandMode(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    status = AlpsCommandModeReadReg(DevCtx, SendCommand, ALPS_REG_BASE_PINNACLE + 0x0008, &regVal);
    AlpsExitCommandMode(DevCtx, SendCommand);

    if (!NT_SUCCESS(status)) {
        return status;
    }

    /* Bit 7 indicates dualpoint trackstick presence (0 on VAIO VPCEJ touchpad-only) */
    if ((regVal & 0x80) == 0) {
        AlpsLogInfo("Pinnacle v3 reg 0x0008=0x%02X (no trackstick)", regVal);
        return STATUS_SUCCESS;
    }

    AlpsLogInfo("Trackstick detected (0x0008=0x%02X); configuring extended passthrough", regVal);

    status = AlpsEnterCommandMode(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        return status;
    }
    status = AlpsCommandModeReadReg(DevCtx, SendCommand, ALPS_REG_BASE_PINNACLE + 0x0008, &regVal);
    if (NT_SUCCESS(status)) {
        status = AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, (UCHAR)(regVal | 0x01));
    }
    AlpsExitCommandMode(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        return status;
    }

    if (NT_SUCCESS(AlpsRptCmd(DevCtx, SendCommand, 0, PS2_CMD_SETSCALE21, param))) {
        UCHAR extCmd[3] = { 0xC8, 0x14, 0x14 };
        UCHAR dummy = 0;
        ULONG i;
        SendCommand(DevCtx, PS2_CMD_SETRES, &dummy, 1, NULL, 0);
        for (i = 0; i < 3; i++) {
            SendCommand(DevCtx, PS2_CMD_SETRATE, &extCmd[i], 1, NULL, 0);
        }
        SendCommand(DevCtx, PS2_CMD_GETINFO, NULL, 0, param, 3);
    }

    status = AlpsEnterCommandMode(DevCtx, SendCommand);
    if (NT_SUCCESS(status)) {
        status = AlpsCommandModeReadReg(DevCtx, SendCommand, ALPS_REG_BASE_PINNACLE + 0x0008, &regVal);
        if (NT_SUCCESS(status)) {
            regVal = (UCHAR)((regVal & ~0x01) | 0x02);
            status = AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, regVal);
        }
        AlpsExitCommandMode(DevCtx, SendCommand);
    }

    return status;
}

NTSTATUS
AlpsV3IdentifyAndInit(
    _Inout_ PDEVICE_CONTEXT DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand
    )
{
    NTSTATUS status;
    UCHAR e6[3] = { 0 };
    UCHAR e7[3] = { 0 };
    UCHAR ec[3] = { 0 };
    UCHAR regVal = 0;
    UCHAR rate = 0x64;

    AlpsLogInfo("Starting ALPS v3 (Pinnacle) identification & initialization");
    InterlockedExchange(&DevCtx->DiagFailStep, 1);

    /* Pause streaming while probing */
    status = SendCommand(DevCtx, PS2_CMD_DISABLE, NULL, 0, NULL, 0);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("PS2_CMD_DISABLE failed: 0x%08X", status);
        return status;
    }

    /* 1. E6 report */
    InterlockedExchange(&DevCtx->DiagFailStep, 2);
    status = AlpsRptCmd(DevCtx, SendCommand, PS2_CMD_SETRES, PS2_CMD_SETSCALE11, e6);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("E6 report failed: 0x%08X", status);
        goto ExitRestoreStream;
    }
    RtlCopyMemory(DevCtx->AlpsState.E6Report, e6, 3);
    AlpsLogInfo("ALPS E6 report: %02X %02X %02X", e6[0], e6[1], e6[2]);

    if ((e6[0] & 0xF8) != 0 || e6[1] != 0 || (e6[2] != 10 && e6[2] != 100)) {
        AlpsLogErr("Unexpected E6 signature (not ALPS): %02X %02X %02X", e6[0], e6[1], e6[2]);
        status = STATUS_NOT_SUPPORTED;
        goto ExitRestoreStream;
    }

    /* 2. E7 report */
    InterlockedExchange(&DevCtx->DiagFailStep, 3);
    status = AlpsRptCmd(DevCtx, SendCommand, PS2_CMD_SETRES, PS2_CMD_SETSCALE21, e7);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("E7 report failed: 0x%08X", status);
        goto ExitRestoreStream;
    }
    RtlCopyMemory(DevCtx->AlpsState.E7Report, e7, 3);
    AlpsLogInfo("ALPS E7 report: %02X %02X %02X", e7[0], e7[1], e7[2]);

    /* 3. EC report */
    InterlockedExchange(&DevCtx->DiagFailStep, 4);
    status = AlpsRptCmd(DevCtx, SendCommand, PS2_CMD_SETRES, PS2_CMD_RESET_WRAP, ec);
    AlpsExitCommandMode(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("EC report failed: 0x%08X", status);
        goto ExitRestoreStream;
    }
    RtlCopyMemory(DevCtx->AlpsState.EcReport, ec, 3);
    AlpsLogInfo("ALPS EC report: %02X %02X %02X", ec[0], ec[1], ec[2]);

    /* Verify Pinnacle v3 signature (e.g. E7 = 73 02 64 or 73 03 50, EC = 88 07 xx / 88 08 xx) */
    InterlockedExchange(&DevCtx->DiagFailStep, 5);
    if (e7[0] != 0x73 || (e7[1] != 0x02 && e7[1] != 0x03) ||
        ec[0] != 0x88 || (ec[1] != 0x07 && ec[1] != 0x08)) {
        AlpsLogErr("Not an ALPS v3 Pinnacle device (E7=%02X %02X %02X EC=%02X %02X %02X)",
                   e7[0], e7[1], e7[2], ec[0], ec[1], ec[2]);
        status = STATUS_NOT_SUPPORTED;
        goto ExitRestoreStream;
    }

    /* 4. Probe/setup trackstick if present (0x0008 bit 7) */
    InterlockedExchange(&DevCtx->DiagFailStep, 6);
    status = AlpsSetupTrackstickV3IfPresent(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("Trackstick probe/setup failed: 0x%08X", status);
        goto ExitRestoreStream;
    }

    /* 5. Enter command mode and run alps_hw_init_v3 register configuration */
    InterlockedExchange(&DevCtx->DiagFailStep, 7);
    status = AlpsEnterCommandMode(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        goto ExitCmdError;
    }

    status = AlpsAbsoluteModeV3(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("AlpsAbsoluteModeV3 failed: 0x%08X", status);
        goto ExitCmdError;
    }

    InterlockedExchange(&DevCtx->DiagFailStep, 8);
    status = AlpsCommandModeReadReg(DevCtx, SendCommand, 0x0006, &regVal);
    if (!NT_SUCCESS(status)) {
        goto ExitCmdError;
    }
    status = AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, (UCHAR)(regVal | 0x01));
    if (!NT_SUCCESS(status)) {
        goto ExitCmdError;
    }

    InterlockedExchange(&DevCtx->DiagFailStep, 9);
    status = AlpsCommandModeReadReg(DevCtx, SendCommand, 0x0007, &regVal);
    if (!NT_SUCCESS(status)) {
        goto ExitCmdError;
    }
    status = AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, (UCHAR)(regVal | 0x01));
    if (!NT_SUCCESS(status)) {
        goto ExitCmdError;
    }

    /* Additional Pinnacle v3 registers from alps_hw_init_v3 (non-fatal if absent on some firmware revs) */
    if (NT_SUCCESS(AlpsCommandModeReadReg(DevCtx, SendCommand, 0x0144, &regVal))) {
        AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, 0x04);
    }
    if (NT_SUCCESS(AlpsCommandModeReadReg(DevCtx, SendCommand, 0x0159, &regVal))) {
        AlpsCommandModeWriteRegDirect(DevCtx, SendCommand, 0x03);
    }
    if (NT_SUCCESS(AlpsCommandModeReadReg(DevCtx, SendCommand, 0x0163, &regVal))) {
        AlpsCommandModeWriteReg(DevCtx, SendCommand, 0x0163, 0x03);
    }
    if (NT_SUCCESS(AlpsCommandModeReadReg(DevCtx, SendCommand, 0x0162, &regVal))) {
        AlpsCommandModeWriteReg(DevCtx, SendCommand, 0x0162, 0x04);
    }

    status = AlpsExitCommandMode(DevCtx, SendCommand);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("AlpsExitCommandMode failed: 0x%08X", status);
        goto ExitRestoreStream;
    }

    /* 6. Set sample rate 100 Hz and enable 6-byte raw packet reporting */
    InterlockedExchange(&DevCtx->DiagFailStep, 10);
    status = SendCommand(DevCtx, PS2_CMD_SETRATE, &rate, 1, NULL, 0);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("PS2_CMD_SETRATE(0x64) failed: 0x%08X", status);
        goto ExitRestoreStream;
    }

    /* Reset state and arm raw mode to activate immediately on 0xF4's 0xFA ACK */
    {
        KIRQL oldIrql;
        KeAcquireSpinLock(&DevCtx->StateLock, &oldIrql);
        AlpsV3ResetState(&DevCtx->AlpsState);
        RtlCopyMemory(DevCtx->AlpsState.E6Report, e6, 3);
        RtlCopyMemory(DevCtx->AlpsState.E7Report, e7, 3);
        RtlCopyMemory(DevCtx->AlpsState.EcReport, ec, 3);
        DevCtx->AlpsState.Identified = TRUE;
        KeReleaseSpinLock(&DevCtx->StateLock, oldIrql);
    }

    InterlockedExchange(&DevCtx->AlpsState.RawModeActive, 0);
    InterlockedExchange(&DevCtx->ActivateRawAfterAck, 1);

    InterlockedExchange(&DevCtx->DiagFailStep, 11);
    status = SendCommand(DevCtx, PS2_CMD_ENABLE, NULL, 0, NULL, 0);
    InterlockedExchange(&DevCtx->ActivateRawAfterAck, 0);
    if (!NT_SUCCESS(status)) {
        AlpsLogErr("PS2_CMD_ENABLE failed: 0x%08X", status);
        InterlockedExchange(&DevCtx->AlpsState.RawModeActive, 0);
        return status;
    }

    InterlockedExchange(&DevCtx->AlpsState.RawModeActive, 1);

    InterlockedExchange(&DevCtx->DiagFailStep, 0);
    AlpsLogInfo("ALPS v3 Pinnacle 6-byte raw mode active (E7=%02X %02X %02X EC=%02X %02X %02X)",
                e7[0], e7[1], e7[2], ec[0], ec[1], ec[2]);
    return STATUS_SUCCESS;

ExitCmdError:
    AlpsExitCommandMode(DevCtx, SendCommand);

ExitRestoreStream:
    SendCommand(DevCtx, PS2_CMD_ENABLE, NULL, 0, NULL, 0);
    return status;
}

VOID
AlpsV3ResetState(
    _Inout_ PALPS_V3_STATE State
    )
{
    State->MultiPacket = FALSE;
    RtlZeroMemory(State->MultiData, sizeof(State->MultiData));
    State->SecondTouchCorner = -1;
    State->PrevFingers = 0;
    RtlZeroMemory(State->ActiveContacts, sizeof(State->ActiveContacts));
    RtlZeroMemory(State->LastValidX, sizeof(State->LastValidX));
    RtlZeroMemory(State->LastValidY, sizeof(State->LastValidY));
    State->LastLeftButton = FALSE;
    State->LastRightButton = FALSE;
    State->JumpSuppressFrames = 0;
    State->FilterActive = FALSE;
    State->FilteredX = 0;
    State->FilteredY = 0;
}

static VOID
AlpsDecodeButtonsV3(
    _Inout_ PALPS_V3_FIELDS Fields,
    _In_reads_bytes_(ALPS_V3_PACKET_SIZE) const UCHAR* P
    )
{
    Fields->Left = (P[3] & 0x01) != 0;
    Fields->Right = (P[3] & 0x02) != 0;
    Fields->Middle = (P[3] & 0x04) != 0;
    Fields->TsLeft = (P[3] & 0x10) != 0;
    Fields->TsRight = (P[3] & 0x20) != 0;
    Fields->TsMiddle = (P[3] & 0x40) != 0;
}

static VOID
AlpsDecodePinnacle(
    _Out_ PALPS_V3_FIELDS Fields,
    _In_reads_bytes_(ALPS_V3_PACKET_SIZE) const UCHAR* P
    )
{
    RtlZeroMemory(Fields, sizeof(*Fields));

    Fields->FirstMp = (P[4] & 0x40) != 0;
    Fields->IsMp = (P[0] & 0x40) != 0;

    if (Fields->IsMp) {
        Fields->BitmapFingers = (LONG)(P[5] & 0x03) + 1;
        Fields->XMap = ((ULONG)(P[4] & 0x7E) << 8) |
                       ((ULONG)(P[1] & 0x7F) << 2) |
                       ((ULONG)(P[0] & 0x30) >> 4);
        Fields->YMap = ((ULONG)(P[3] & 0x70) << 4) |
                       ((ULONG)(P[2] & 0x7F) << 1) |
                       ((ULONG)(P[4] & 0x01));
    } else {
        Fields->StX = (LONG)(((ULONG)(P[1] & 0x7F) << 4) |
                             ((ULONG)(P[4] & 0x30) >> 2) |
                             ((ULONG)(P[0] & 0x30) >> 4));
        Fields->StY = (LONG)(((ULONG)(P[2] & 0x7F) << 4) |
                             ((ULONG)(P[4] & 0x0F)));
        Fields->Pressure = (LONG)(P[5] & 0x7F);
        AlpsDecodeButtonsV3(Fields, P);
    }
}

static VOID
AlpsGetBitmapPoints(
    _In_ ULONG Map,
    _Out_ PALPS_BITMAP_POINT Low,
    _Out_ PALPS_BITMAP_POINT High,
    _Out_ PLONG Fingers
    )
{
    PALPS_BITMAP_POINT point = Low;
    LONG i;
    LONG prevBit = 0;

    Low->StartBit = 0;
    Low->NumBits = 0;
    High->StartBit = 0;
    High->NumBits = 0;
    *Fingers = 0;

    for (i = 0; Map != 0; i++, Map >>= 1) {
        LONG bit = (LONG)(Map & 1);
        if (bit) {
            if (!prevBit) {
                point->StartBit = i;
                point->NumBits = 0;
                (*Fingers)++;
            }
            point->NumBits++;
        } else {
            if (prevBit) {
                point = High;
            }
        }
        prevBit = bit;
    }
}

static LONG
AlpsProcessBitmap(
    _Inout_ PALPS_V3_STATE State,
    _Inout_ PALPS_V3_FIELDS Fields
    )
{
    LONG i;
    LONG fingersX = 0;
    LONG fingersY = 0;
    LONG fingers;
    ALPS_BITMAP_POINT xLow, xHigh;
    ALPS_BITMAP_POINT yLow, yHigh;
    ALPS_CONTACT_POINT corner[4];

    if (Fields->XMap == 0 || Fields->YMap == 0) {
        return 0;
    }

    AlpsGetBitmapPoints(Fields->XMap, &xLow, &xHigh, &fingersX);
    AlpsGetBitmapPoints(Fields->YMap, &yLow, &yHigh, &fingersY);

    fingers = (fingersX > fingersY) ? fingersX : fingersY;

    if (fingersX == 1) {
        i = (xLow.NumBits - 1) / 2;
        xLow.NumBits = xLow.NumBits - i;
        xHigh.StartBit = xLow.StartBit + i;
        xHigh.NumBits = (i > 1) ? i : 1;
    }

    if (fingersY == 1) {
        i = (yLow.NumBits - 1) / 2;
        yLow.NumBits = yLow.NumBits - i;
        yHigh.StartBit = yLow.StartBit + i;
        yHigh.NumBits = (i > 1) ? i : 1;
    }

    /* Top-left */
    corner[0].X = (ALPS_V3_X_MAX * (2 * xLow.StartBit + xLow.NumBits - 1)) / (2 * (ALPS_V3_X_BITS - 1));
    corner[0].Y = (ALPS_V3_Y_MAX * (2 * yLow.StartBit + yLow.NumBits - 1)) / (2 * (ALPS_V3_Y_BITS - 1));

    /* Top-right */
    corner[1].X = (ALPS_V3_X_MAX * (2 * xHigh.StartBit + xHigh.NumBits - 1)) / (2 * (ALPS_V3_X_BITS - 1));
    corner[1].Y = (ALPS_V3_Y_MAX * (2 * yLow.StartBit + yLow.NumBits - 1)) / (2 * (ALPS_V3_Y_BITS - 1));

    /* Bottom-right */
    corner[2].X = (ALPS_V3_X_MAX * (2 * xHigh.StartBit + xHigh.NumBits - 1)) / (2 * (ALPS_V3_X_BITS - 1));
    corner[2].Y = (ALPS_V3_Y_MAX * (2 * yHigh.StartBit + yHigh.NumBits - 1)) / (2 * (ALPS_V3_Y_BITS - 1));

    /* Bottom-left */
    corner[3].X = (ALPS_V3_X_MAX * (2 * xLow.StartBit + xLow.NumBits - 1)) / (2 * (ALPS_V3_X_BITS - 1));
    corner[3].Y = (ALPS_V3_Y_MAX * (2 * yHigh.StartBit + yHigh.NumBits - 1)) / (2 * (ALPS_V3_Y_BITS - 1));

    /* V3 bitmap Y axis is inverted relative to position packet Y */
    for (i = 0; i < 4; i++) {
        corner[i].Y = ALPS_V3_Y_MAX - corner[i].Y;
    }

    /* Latch opposite corner once per 2-finger touch sequence */
    if (State->SecondTouchCorner == -1) {
        LONGLONG closest = 0x7FFFFFFFFFFFFFFFLL;
        LONG bestCorner = 0;

        for (i = 0; i < 4; i++) {
            LONGLONG dx = (LONGLONG)Fields->StX - corner[i].X;
            LONGLONG dy = (LONGLONG)Fields->StY - corner[i].Y;
            LONGLONG distSq = dx * dx + dy * dy;
            if (distSq < closest) {
                closest = distSq;
                bestCorner = i;
            }
        }

        State->SecondTouchCorner = (bestCorner + 2) % 4;
    }

    Fields->Mt[0].X = Fields->StX;
    Fields->Mt[0].Y = Fields->StY;
    Fields->Mt[1] = corner[State->SecondTouchCorner];

    return fingers;
}

static VOID
AlpsFilterSingleTouch(
    _Inout_ PALPS_V3_STATE State,
    _In_ LONG RawX,
    _In_ LONG RawY,
    _Out_ PUSHORT OutX,
    _Out_ PUSHORT OutY
    )
{
    LONG targetX = RawX << 4;
    LONG targetY = RawY << 4;

    if (!State->FilterActive) {
        State->FilteredX = targetX;
        State->FilteredY = targetY;
        State->FilterActive = TRUE;
        *OutX = (USHORT)RawX;
        *OutY = (USHORT)RawY;
        return;
    }

    {
        LONG dxFp = targetX - State->FilteredX;
        LONG dyFp = targetY - State->FilteredY;
        LONG absDx = (dxFp >= 0) ? dxFp : -dxFp;
        LONG absDy = (dyFp >= 0) ? dyFp : -dyFp;
        LONG distFp = absDx + absDy;
        LONG alpha;

        if (absDx <= 20 && absDy <= 20) {
            /* Stationary micro-tremor / capacitive LSB noise damping */
            alpha = 2;
        } else if (distFp <= 112) {
            /* Slow precision aiming: suppress jitter and spurious velocity spikes */
            alpha = 5;
        } else if (distFp <= 288) {
            /* Medium pointer speed */
            alpha = 10;
        } else {
            /* Fast flick: zero-lag passthrough */
            alpha = 16;
        }

        if (alpha == 16) {
            State->FilteredX = targetX;
            State->FilteredY = targetY;
        } else {
            State->FilteredX += (dxFp * alpha + ((dxFp >= 0) ? 8 : -8)) / 16;
            State->FilteredY += (dyFp * alpha + ((dyFp >= 0) ? 8 : -8)) / 16;
        }
    }

    *OutX = (USHORT)ClampLong((State->FilteredX + 8) >> 4, 0, PTP_LOGICAL_MAX_X);
    *OutY = (USHORT)ClampLong((State->FilteredY + 8) >> 4, 0, PTP_LOGICAL_MAX_Y);
}

static LONG
AlpsCalibrateAxisRange(
    _In_ LONG Val,
    _In_ LONG InMin,
    _In_ LONG InMax,
    _In_ LONG OutMin,
    _In_ LONG OutMax
    )
{
    LONG inSpan = InMax - InMin;
    LONG outSpan = OutMax - OutMin;

    if (Val <= InMin) {
        return OutMin;
    }
    if (Val >= InMax || inSpan <= 0) {
        return OutMax;
    }
    return OutMin + ((Val - InMin) * outSpan + (inSpan / 2)) / inSpan;
}

BOOLEAN
AlpsV3ProcessPacket(
    _Inout_ PDEVICE_CONTEXT DevCtx,
    _In_reads_bytes_(ALPS_V3_PACKET_SIZE) const UCHAR* Packet,
    _In_ UCHAR SelectiveReportingFlags,
    _Out_ PPTP_INPUT_REPORT OutReport,
    _Out_ PPTP_MOUSE_REPORT OutMouseReport,
    _Out_ PBOOLEAN OutHasMouseReport
    )
{
    PALPS_V3_STATE state = &DevCtx->AlpsState;
    ALPS_V3_FIELDS f;
    LONG fingers = 0;
    LONG pressureThresh;
    BOOLEAN surfaceEnabled;
    BOOLEAN buttonEnabled;
    BOOLEAN emitReport = FALSE;
    BOOLEAN leftBtn;
    BOOLEAN rightBtn;
    BOOLEAN buttonsChanged;
    USHORT curX[PTP_MAX_CONTACTS] = { 0 };
    USHORT curY[PTP_MAX_CONTACTS] = { 0 };
    UCHAR slotIdx = 0;
    ULONG i;

    RtlZeroMemory(OutReport, sizeof(*OutReport));
    RtlZeroMemory(OutMouseReport, sizeof(*OutMouseReport));
    *OutHasMouseReport = FALSE;
    pressureThresh = state->ActiveContacts[0] ? ALPS_V3_PRESSURE_OFF : ALPS_V3_PRESSURE_ON;

    /* Discard trackstick-only packets if any arrive (0x3F marker in byte 5) */
    if (Packet[5] == 0x3F) {
        return FALSE;
    }

    AlpsDecodePinnacle(&f, Packet);

    if (state->MultiPacket) {
        if (f.IsMp) {
            ALPS_V3_FIELDS posFields;
            AlpsDecodePinnacle(&posFields, state->MultiData);
            posFields.XMap = f.XMap;
            posFields.YMap = f.YMap;
            posFields.BitmapFingers = f.BitmapFingers;

            fingers = AlpsProcessBitmap(state, &posFields);
            if (fingers == 0) {
                /* Empty bitmap fallback to single-touch position packet */
                fingers = (posFields.Pressure >= pressureThresh) ? 1 : 0;
            }
            f = posFields;
            state->MultiPacket = FALSE;
        } else {
            /* Multi-packet sequence interrupted by a normal position packet */
            state->MultiPacket = FALSE;
        }
    }

    /* Ignore orphan bitmap packets */
    if (f.IsMp && fingers == 0) {
        return FALSE;
    }

    /* Wait for paired bitmap packet after FirstMp position packet */
    if (!state->MultiPacket && f.FirstMp && fingers == 0) {
        state->MultiPacket = TRUE;
        RtlCopyMemory(state->MultiData, Packet, ALPS_V3_PACKET_SIZE);
        return FALSE;
    }

    if (fingers == 0) {
        if (f.Pressure >= pressureThresh && (f.StX != 0 || f.StY != 0)) {
            fingers = 1;
        } else if (f.Pressure == 0 && (f.StX != 0 || f.StY != 0) && state->ActiveContacts[0]) {
            /*
             * Hardware occasionally sends a single spurious Z=0 packet mid-stream
             * while X,Y remain non-zero. Real lift-offs send X=Y=Z=0.
             * Still process physical button changes if any occurred.
             */
            leftBtn = f.Left;
            rightBtn = f.Right;
            buttonsChanged = (leftBtn != state->LastLeftButton) || (rightBtn != state->LastRightButton);
            if (!buttonsChanged) {
                return FALSE;
            }
            fingers = state->PrevFingers;
            for (i = 0; i < PTP_MAX_CONTACTS; i++) {
                curX[i] = state->LastValidX[i];
                curY[i] = state->LastValidY[i];
            }
            goto BuildReport;
        }
    }

    if (fingers > PTP_MAX_CONTACTS) {
        fingers = PTP_MAX_CONTACTS;
    }

    if (fingers < 2) {
        state->SecondTouchCorner = -1;
    }

    if (fingers == 1) {
        LONG rawX = f.StX;
        LONG rawY = f.StY;
        LONG newX = AlpsCalibrateAxisRange(
            rawX,
            ALPS_V3_CAL_MIN_X,
            ALPS_V3_CAL_MAX_X,
            ALPS_V3_CAL_OUT_MIN_X,
            ALPS_V3_CAL_OUT_MAX_X
        );
        LONG newY = ClampLong(rawY, 0, PTP_LOGICAL_MAX_Y);

        if (rawX < DevCtx->DiagMinX) {
            InterlockedExchange(&DevCtx->DiagMinX, rawX);
        }
        if (rawX > DevCtx->DiagMaxX) {
            InterlockedExchange(&DevCtx->DiagMaxX, rawX);
        }
        if (rawY < DevCtx->DiagMinY) {
            InterlockedExchange(&DevCtx->DiagMinY, rawY);
        }
        if (rawY > DevCtx->DiagMaxY) {
            InterlockedExchange(&DevCtx->DiagMaxY, rawY);
        }

        /*
         * 1-frame transition glitch suppression: when dropping from 2 fingers to 1,
         * ALPS v3 Semi-MT can emit a single anomalous jump frame. Hold previous
         * valid coordinates for 1 frame if delta exceeds ALPS_V3_POS_JUMP_THRESH.
         */
        if (state->PrevFingers == 2 && state->ActiveContacts[0]) {
            if (AbsDiffLong(newX, state->LastValidX[0]) > ALPS_V3_POS_JUMP_THRESH ||
                AbsDiffLong(newY, state->LastValidY[0]) > ALPS_V3_POS_JUMP_THRESH) {
                state->JumpSuppressFrames = 1;
            }
        }

        if (state->JumpSuppressFrames > 0) {
            state->JumpSuppressFrames--;
            curX[0] = state->LastValidX[0];
            curY[0] = state->LastValidY[0];
            state->FilteredX = (LONG)curX[0] << 4;
            state->FilteredY = (LONG)curY[0] << 4;
            state->FilterActive = TRUE;
        } else {
            AlpsFilterSingleTouch(state, newX, newY, &curX[0], &curY[0]);
        }
    } else if (fingers == 2) {
        state->JumpSuppressFrames = 0;
        state->FilterActive = FALSE;
        curX[0] = (USHORT)ClampLong(f.Mt[0].X, 0, PTP_LOGICAL_MAX_X);
        curY[0] = (USHORT)ClampLong(f.Mt[0].Y, 0, PTP_LOGICAL_MAX_Y);
        curX[1] = (USHORT)ClampLong(f.Mt[1].X, 0, PTP_LOGICAL_MAX_X);
        curY[1] = (USHORT)ClampLong(f.Mt[1].Y, 0, PTP_LOGICAL_MAX_Y);
    } else {
        state->JumpSuppressFrames = 0;
        state->FilterActive = FALSE;
    }

    leftBtn = f.Left;
    rightBtn = f.Right;
    buttonsChanged = (leftBtn != state->LastLeftButton) || (rightBtn != state->LastRightButton);

BuildReport:
    surfaceEnabled = (SelectiveReportingFlags & PTP_SELECTIVE_SURFACE_SWITCH) != 0;
    buttonEnabled = (SelectiveReportingFlags & PTP_SELECTIVE_BUTTON_SWITCH) != 0;

    if (!surfaceEnabled) {
        fingers = 0;
        state->FilterActive = FALSE;
    }

    OutReport->ReportId = PTP_REPORT_ID_INPUT;
    OutReport->ScanTime = (USHORT)((KeQueryInterruptTime() / 1000ULL) & 0xFFFFULL);
    OutReport->Buttons = 0x00;  /* Discrete physical buttons are reported via Mouse TLC (Report ID 6) */

    for (i = 0; i < PTP_MAX_CONTACTS; i++) {
        if ((LONG)i < fingers) {
            OutReport->Contacts[slotIdx].Flags = PTP_CONTACT_FLAGS(TRUE, TRUE, i);
            OutReport->Contacts[slotIdx].X = curX[i];
            OutReport->Contacts[slotIdx].Y = curY[i];
            state->LastValidX[i] = curX[i];
            state->LastValidY[i] = curY[i];
            state->ActiveContacts[i] = TRUE;
            slotIdx++;
            emitReport = TRUE;
        } else if (state->ActiveContacts[i]) {
            /* Final lift-off frame: Tip Switch = 0, Confidence = 1, last valid X/Y */
            OutReport->Contacts[slotIdx].Flags = PTP_CONTACT_FLAGS(FALSE, TRUE, i);
            OutReport->Contacts[slotIdx].X = state->LastValidX[i];
            OutReport->Contacts[slotIdx].Y = state->LastValidY[i];
            state->ActiveContacts[i] = FALSE;
            slotIdx++;
            emitReport = TRUE;
        }
    }

    /*
     * If all contacts just lifted (fingers == 0), set ContactCount to 0 when no
     * lift slots were needed, or slotIdx if lift-off frames are included.
     * Note: Windows PTP accepts both; setting ContactCount = slotIdx delivers
     * exact lift-off coordinates for tap/gesture detection.
     */
    OutReport->ContactCount = slotIdx;

    if (buttonsChanged) {
        BOOLEAN prevAny = state->LastLeftButton || state->LastRightButton;
        BOOLEAN nowAny = leftBtn || rightBtn;
        LONG p03 = ((LONG)Packet[0] << 24) | ((LONG)Packet[1] << 16) | ((LONG)Packet[2] << 8) | (LONG)Packet[3];
        LONG p45 = ((LONG)Packet[4] << 8) | (LONG)Packet[5];

        if (!prevAny && nowAny) {
            InterlockedIncrement(&DevCtx->DiagBtnPressCount);
            InterlockedExchange(&DevCtx->DiagLastBtnPressPkt03, p03);
            InterlockedExchange(&DevCtx->DiagLastBtnPressPkt45, p45);
        } else if (prevAny && !nowAny) {
            InterlockedIncrement(&DevCtx->DiagBtnRelCount);
            InterlockedExchange(&DevCtx->DiagLastBtnRelPkt03, p03);
            InterlockedExchange(&DevCtx->DiagLastBtnRelPkt45, p45);
        }
        AlpsQueueDiagUpdate(DevCtx);

        OutMouseReport->ReportId = PTP_REPORT_ID_MOUSE;
        OutMouseReport->Buttons = buttonEnabled
            ? (UCHAR)((leftBtn ? 0x01 : 0x00) | (rightBtn ? 0x02 : 0x00))
            : 0x00;
        OutMouseReport->DeltaX = 0;
        OutMouseReport->DeltaY = 0;
        *OutHasMouseReport = TRUE;
    }

    state->PrevFingers = fingers;
    state->LastLeftButton = leftBtn;
    state->LastRightButton = rightBtn;

    return emitReport;
}
