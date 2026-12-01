#pragma once

#include <ntddk.h>
#include "HidDescriptor.h"

/* Standard PS/2 Mouse Commands */
#define PS2_CMD_SETRES              0xE8    /* Set Resolution (1 arg byte) */
#define PS2_CMD_SETSCALE11          0xE6    /* Set Scaling 1:1 (0 arg bytes) */
#define PS2_CMD_SETSCALE21          0xE7    /* Set Scaling 2:1 (0 arg bytes) */
#define PS2_CMD_GETINFO             0xE9    /* Status Request (3 resp bytes) */
#define PS2_CMD_SETSTREAM           0xEA    /* Set Stream Mode (0 arg bytes) */
#define PS2_CMD_SETPOLL             0xF0    /* Set Remote/Poll Mode (0 arg bytes) */
#define PS2_CMD_GETID               0xF2    /* Read Device ID (1 resp byte) */
#define PS2_CMD_SETRATE             0xF3    /* Set Sample Rate (1 arg byte) */
#define PS2_CMD_ENABLE              0xF4    /* Enable Data Reporting */
#define PS2_CMD_DISABLE             0xF5    /* Disable Data Reporting */
#define PS2_CMD_RESET_DIS           0xF6    /* Set Defaults */
#define PS2_CMD_RESET_WRAP          0xEC    /* Reset Wrap Mode (ALPS command mode knock) */
#define PS2_CMD_NIBBLE_10           0xF2    /* ALPS v3 nibble 0xA */

/* ALPS v3 Pinnacle Hardware Constants */
#define ALPS_V3_PACKET_SIZE         6
#define ALPS_V3_BYTE0_MASK          0x8F
#define ALPS_V3_BYTE0_VALUE         0x8F
#define ALPS_V3_X_MAX               2000
#define ALPS_V3_Y_MAX               1400
#define ALPS_V3_X_BITS              15
#define ALPS_V3_Y_BITS              11
#define ALPS_REG_BASE_PINNACLE      0x0000
#define ALPS_V3_POS_JUMP_THRESH     170
#define ALPS_V3_PRESSURE_ON         22
#define ALPS_V3_PRESSURE_OFF        8

/*
 * Symmetrize X hardware range (measured 104..1852) to 95..1905 inside 0..2000
 * so the right edge reaches Windows' edge-drag margin symmetrically with left/Y
 * without shrinking the inner working area.
 */
#define ALPS_V3_CAL_MIN_X           104
#define ALPS_V3_CAL_MAX_X           1852
#define ALPS_V3_CAL_OUT_MIN_X       95
#define ALPS_V3_CAL_OUT_MAX_X       1905

struct _DEVICE_CONTEXT;

/* PS/2 synchronous transport callback provided by Ps2Filter.c */
typedef NTSTATUS (*PFN_PS2_COMMAND)(
    _In_ struct _DEVICE_CONTEXT* DevCtx,
    _In_ UCHAR Command,
    _In_opt_ const UCHAR* ParamOut,
    _In_ ULONG ParamOutLen,
    _Out_writes_opt_(ParamInLen) UCHAR* ParamIn,
    _In_ ULONG ParamInLen
    );

typedef struct _ALPS_BITMAP_POINT {
    LONG StartBit;
    LONG NumBits;
} ALPS_BITMAP_POINT, *PALPS_BITMAP_POINT;

typedef struct _ALPS_CONTACT_POINT {
    LONG X;
    LONG Y;
} ALPS_CONTACT_POINT, *PALPS_CONTACT_POINT;

typedef struct _ALPS_V3_FIELDS {
    BOOLEAN FirstMp;
    BOOLEAN IsMp;
    BOOLEAN Left;
    BOOLEAN Right;
    BOOLEAN Middle;
    BOOLEAN TsLeft;
    BOOLEAN TsRight;
    BOOLEAN TsMiddle;
    LONG StX;
    LONG StY;
    LONG Pressure;
    ULONG XMap;
    ULONG YMap;
    LONG BitmapFingers;
    ALPS_CONTACT_POINT Mt[2];
} ALPS_V3_FIELDS, *PALPS_V3_FIELDS;

typedef struct _ALPS_V3_STATE {
    BOOLEAN Identified;
    volatile LONG RawModeActive;
    UCHAR E6Report[3];
    UCHAR E7Report[3];
    UCHAR EcReport[3];

    /* Multi-packet assembly state */
    BOOLEAN MultiPacket;
    UCHAR MultiData[ALPS_V3_PACKET_SIZE];
    LONG SecondTouchCorner;

    /* Semi-MT -> PTP Contact ID & debounce state */
    LONG PrevFingers;
    BOOLEAN ActiveContacts[PTP_MAX_CONTACTS];
    USHORT LastValidX[PTP_MAX_CONTACTS];
    USHORT LastValidY[PTP_MAX_CONTACTS];
    BOOLEAN LastLeftButton;
    BOOLEAN LastRightButton;
    ULONG JumpSuppressFrames;

    /* 1-finger fixed-point (Q4) precision filter state */
    BOOLEAN FilterActive;
    LONG FilteredX;
    LONG FilteredY;
} ALPS_V3_STATE, *PALPS_V3_STATE;

NTSTATUS
AlpsV3IdentifyAndInit(
    _Inout_ struct _DEVICE_CONTEXT* DevCtx,
    _In_ PFN_PS2_COMMAND SendCommand
    );

VOID
AlpsV3ResetState(
    _Inout_ PALPS_V3_STATE State
    );

BOOLEAN
AlpsV3ProcessPacket(
    _Inout_ struct _DEVICE_CONTEXT* DevCtx,
    _In_reads_bytes_(ALPS_V3_PACKET_SIZE) const UCHAR* Packet,
    _In_ UCHAR SelectiveReportingFlags,
    _Out_ PPTP_INPUT_REPORT OutReport,
    _Out_ PPTP_MOUSE_REPORT OutMouseReport,
    _Out_ PBOOLEAN OutHasMouseReport
    );
