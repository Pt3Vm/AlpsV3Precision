#pragma once

#include <ntddk.h>

#define PTP_REPORT_ID_INPUT             0x01
#define PTP_REPORT_ID_DEVICE_CAPS       0x02
#define PTP_REPORT_ID_INPUT_MODE        0x03
#define PTP_REPORT_ID_SELECTIVE_REPORT  0x04
#define PTP_REPORT_ID_THQA_CERT         0x05
#define PTP_REPORT_ID_MOUSE             0x06

#define PTP_MAX_CONTACTS                2
#define PTP_BUTTON_TYPE_CLICKPAD        0
#define PTP_BUTTON_TYPE_PRESSURE_PAD    1
#define PTP_BUTTON_TYPE_DISCRETE        2

#define PTP_BUTTON_INTEGRATED           0x01    /* Button 1 (Page 0x09, Usage 0x01): Integrated clickpad */
#define PTP_BUTTON_EXTERNAL_PRIMARY     0x02    /* Button 2 (Page 0x09, Usage 0x02): Discrete Left */
#define PTP_BUTTON_EXTERNAL_SECONDARY   0x04    /* Button 3 (Page 0x09, Usage 0x03): Discrete Right */

#define PTP_INPUT_MODE_MOUSE            0x00
#define PTP_INPUT_MODE_TOUCHPAD         0x03

#define PTP_SELECTIVE_SURFACE_SWITCH    0x01
#define PTP_SELECTIVE_BUTTON_SWITCH     0x02
#define PTP_SELECTIVE_DEFAULT           (PTP_SELECTIVE_SURFACE_SWITCH | PTP_SELECTIVE_BUTTON_SWITCH)

#define PTP_LOGICAL_MAX_X               2000
#define PTP_LOGICAL_MAX_Y               1400
#define PTP_PHYSICAL_MAX_X_01MM         6400    /* 64.00 mm (matches ALPS v3 31.25 counts/mm & HLK >= 64mm min) */
#define PTP_PHYSICAL_MAX_Y_01MM         4480    /* 44.80 mm (1:1 aspect DPI with X) */

#include <pshpack1.h>

typedef struct _PTP_CONTACT_REPORT {
    UCHAR Flags;        /* Bit 0: TipSwitch, Bit 1: Confidence, Bits 2..5: ContactId, Bits 6..7: 0 */
    USHORT X;           /* 0..2000 */
    USHORT Y;           /* 0..1400 */
} PTP_CONTACT_REPORT, *PPTP_CONTACT_REPORT;

typedef struct _PTP_INPUT_REPORT {
    UCHAR ReportId;                         /* 0x01 */
    PTP_CONTACT_REPORT Contacts[PTP_MAX_CONTACTS];
    USHORT ScanTime;                        /* 100 us units */
    UCHAR ContactCount;                     /* Number of valid contacts in this frame */
    UCHAR Buttons;                          /* Bit 0: Button 1 (Clickpad=0), Bit 1: Button 2 (Ext Left), Bit 2: Button 3 (Ext Right) */
} PTP_INPUT_REPORT, *PPTP_INPUT_REPORT;

typedef struct _PTP_DEVICE_CAPS_REPORT {
    UCHAR ReportId;                         /* 0x02 */
    UCHAR Capabilities;                     /* Bits 0..3: ContactCountMax (2), Bits 4..7: ButtonType (2 = Discrete) */
} PTP_DEVICE_CAPS_REPORT, *PPTP_DEVICE_CAPS_REPORT;

typedef struct _PTP_INPUT_MODE_REPORT {
    UCHAR ReportId;                         /* 0x03 */
    UCHAR InputMode;                        /* 0x00 = Mouse, 0x03 = Precision Touchpad */
} PTP_INPUT_MODE_REPORT, *PPTP_INPUT_MODE_REPORT;

typedef struct _PTP_SELECTIVE_REPORTING_REPORT {
    UCHAR ReportId;                         /* 0x04 */
    UCHAR Flags;                            /* Bit 0: SurfaceSwitch, Bit 1: ButtonSwitch */
} PTP_SELECTIVE_REPORTING_REPORT, *PPTP_SELECTIVE_REPORTING_REPORT;

typedef struct _PTP_THQA_CERT_REPORT {
    UCHAR ReportId;                         /* 0x05 */
    UCHAR Blob[256];
} PTP_THQA_CERT_REPORT, *PPTP_THQA_CERT_REPORT;

typedef struct _PTP_MOUSE_REPORT {
    UCHAR ReportId;                         /* 0x06 */
    UCHAR Buttons;                          /* Bit 0: Left (Button 1), Bit 1: Right (Button 2) */
    CHAR DeltaX;                            /* Relative X (-127..127) */
    CHAR DeltaY;                            /* Relative Y (-127..127) */
} PTP_MOUSE_REPORT, *PPTP_MOUSE_REPORT;

#include <poppack.h>

C_ASSERT(sizeof(PTP_CONTACT_REPORT) == 5);
C_ASSERT(sizeof(PTP_INPUT_REPORT) == 15);
C_ASSERT(sizeof(PTP_DEVICE_CAPS_REPORT) == 2);
C_ASSERT(sizeof(PTP_INPUT_MODE_REPORT) == 2);
C_ASSERT(sizeof(PTP_SELECTIVE_REPORTING_REPORT) == 2);
C_ASSERT(sizeof(PTP_THQA_CERT_REPORT) == 257);
C_ASSERT(sizeof(PTP_MOUSE_REPORT) == 4);

#define PTP_CONTACT_FLAGS(TipSwitch, Confidence, ContactId) \
    ((UCHAR)(((TipSwitch) ? 0x01 : 0x00) | ((Confidence) ? 0x02 : 0x00) | (((ContactId) & 0x0F) << 2)))

/*
 * Windows Precision Touchpad compliant HID Report Descriptor:
 * - TLC 1: Digitizers / Touch Pad (0x0D / 0x05)
 *   - Report ID 1 (Input): 2x Finger collections + ScanTime + ContactCount + Buttons 1..3 (Discrete on 2 & 3)
 *   - Report ID 2 (Feature): ContactCountMax (2) + ButtonType (2 = Non-Clickable / Discrete)
 *   - Report ID 5 (Feature): 256-byte THQA Certification Blob (0xFF00 / 0xC5)
 * - TLC 2: Digitizers / Device Configuration (0x0D / 0x0E)
 *   - Report ID 3 (Feature): Input Mode (0x52)
 *   - Report ID 4 (Feature): Selective Reporting (0x57 SurfaceSwitch, 0x58 ButtonSwitch)
 */
static const UCHAR g_PtpHidReportDescriptor[] = {
    /* Top-Level Collection 1: Touch Pad */
    0x05, 0x0D,                         /* USAGE_PAGE (Digitizers) */
    0x09, 0x05,                         /* USAGE (Touch Pad) */
    0xA1, 0x01,                         /* COLLECTION (Application) */
        0x85, PTP_REPORT_ID_INPUT,      /*   REPORT_ID (1) */

        /* Finger 0 */
        0x09, 0x22,                     /*   USAGE (Finger) */
        0xA1, 0x02,                     /*   COLLECTION (Logical) */
            0x05, 0x0D,                 /*     USAGE_PAGE (Digitizers) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x25, 0x01,                 /*     LOGICAL_MAXIMUM (1) */
            0x75, 0x01,                 /*     REPORT_SIZE (1) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x09, 0x42,                 /*     USAGE (Tip Switch) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x09, 0x47,                 /*     USAGE (Confidence) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x25, 0x01,                 /*     LOGICAL_MAXIMUM (1) */
            0x75, 0x04,                 /*     REPORT_SIZE (4) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x09, 0x51,                 /*     USAGE (Contact Identifier) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x75, 0x02,                 /*     REPORT_SIZE (2) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x81, 0x03,                 /*     INPUT (Cnst,Var,Abs) - 2-bit pad */

            0x05, 0x01,                 /*     USAGE_PAGE (Generic Desktop) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x35, 0x00,                 /*     PHYSICAL_MINIMUM (0) */
            0x55, 0x0D,                 /*     UNIT_EXPONENT (-3) */
            0x65, 0x11,                 /*     UNIT (SI Lin: cm) -> 0.01 mm */
            0x75, 0x10,                 /*     REPORT_SIZE (16) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x09, 0x30,                 /*     USAGE (X) */
            0x26, 0xD0, 0x07,           /*     LOGICAL_MAXIMUM (2000) */
            0x46, 0x00, 0x19,           /*     PHYSICAL_MAXIMUM (6400) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x09, 0x31,                 /*     USAGE (Y) */
            0x26, 0x78, 0x05,           /*     LOGICAL_MAXIMUM (1400) */
            0x46, 0x80, 0x11,           /*     PHYSICAL_MAXIMUM (4480) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
        0xC0,                           /*   END_COLLECTION (Finger 0) */

        /* Reset physical / unit globals before Finger 1 */
        0x35, 0x00,                     /*   PHYSICAL_MINIMUM (0) */
        0x45, 0x00,                     /*   PHYSICAL_MAXIMUM (0) */
        0x55, 0x00,                     /*   UNIT_EXPONENT (0) */
        0x65, 0x00,                     /*   UNIT (None) */

        /* Finger 1 */
        0x05, 0x0D,                     /*   USAGE_PAGE (Digitizers) */
        0x09, 0x22,                     /*   USAGE (Finger) */
        0xA1, 0x02,                     /*   COLLECTION (Logical) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x25, 0x01,                 /*     LOGICAL_MAXIMUM (1) */
            0x75, 0x01,                 /*     REPORT_SIZE (1) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x09, 0x42,                 /*     USAGE (Tip Switch) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x09, 0x47,                 /*     USAGE (Confidence) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x25, 0x01,                 /*     LOGICAL_MAXIMUM (1) */
            0x75, 0x04,                 /*     REPORT_SIZE (4) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x09, 0x51,                 /*     USAGE (Contact Identifier) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x75, 0x02,                 /*     REPORT_SIZE (2) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x81, 0x03,                 /*     INPUT (Cnst,Var,Abs) - 2-bit pad */

            0x05, 0x01,                 /*     USAGE_PAGE (Generic Desktop) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x35, 0x00,                 /*     PHYSICAL_MINIMUM (0) */
            0x55, 0x0D,                 /*     UNIT_EXPONENT (-3) */
            0x65, 0x11,                 /*     UNIT (SI Lin: cm) -> 0.01 mm */
            0x75, 0x10,                 /*     REPORT_SIZE (16) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x09, 0x30,                 /*     USAGE (X) */
            0x26, 0xD0, 0x07,           /*     LOGICAL_MAXIMUM (2000) */
            0x46, 0x00, 0x19,           /*     PHYSICAL_MAXIMUM (6400) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x09, 0x31,                 /*     USAGE (Y) */
            0x26, 0x78, 0x05,           /*     LOGICAL_MAXIMUM (1400) */
            0x46, 0x80, 0x11,           /*     PHYSICAL_MAXIMUM (4480) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
        0xC0,                           /*   END_COLLECTION (Finger 1) */

        /* Scan Time (100 us units) */
        0x05, 0x0D,                     /*   USAGE_PAGE (Digitizers) */
        0x55, 0x0C,                     /*   UNIT_EXPONENT (-4) */
        0x66, 0x01, 0x10,               /*   UNIT (SI Lin: Seconds) -> 100 us */
        0x35, 0x00,                     /*   PHYSICAL_MINIMUM (0) */
        0x47, 0xFF, 0xFF, 0x00, 0x00,   /*   PHYSICAL_MAXIMUM (65535) */
        0x15, 0x00,                     /*   LOGICAL_MINIMUM (0) */
        0x27, 0xFF, 0xFF, 0x00, 0x00,   /*   LOGICAL_MAXIMUM (65535) */
        0x75, 0x10,                     /*   REPORT_SIZE (16) */
        0x95, 0x01,                     /*   REPORT_COUNT (1) */
        0x09, 0x56,                     /*   USAGE (Scan Time) */
        0x81, 0x02,                     /*   INPUT (Data,Var,Abs) */

        /* Reset physical / unit globals */
        0x45, 0x00,                     /*   PHYSICAL_MAXIMUM (0) */
        0x55, 0x00,                     /*   UNIT_EXPONENT (0) */
        0x65, 0x00,                     /*   UNIT (None) */

        /* Contact Count */
        0x09, 0x54,                     /*   USAGE (Contact Count) */
        0x15, 0x00,                     /*   LOGICAL_MINIMUM (0) */
        0x25, 0x02,                     /*   LOGICAL_MAXIMUM (2) */
        0x75, 0x08,                     /*   REPORT_SIZE (8) */
        0x95, 0x01,                     /*   REPORT_COUNT (1) */
        0x81, 0x02,                     /*   INPUT (Data,Var,Abs) */

        /* Physical Left & Right Buttons (Discrete: Button 2 = Ext Left, Button 3 = Ext Right) */
        0x05, 0x09,                     /*   USAGE_PAGE (Button) */
        0x19, 0x01,                     /*   USAGE_MINIMUM (Button 1) */
        0x29, 0x03,                     /*   USAGE_MAXIMUM (Button 3) */
        0x15, 0x00,                     /*   LOGICAL_MINIMUM (0) */
        0x25, 0x01,                     /*   LOGICAL_MAXIMUM (1) */
        0x75, 0x01,                     /*   REPORT_SIZE (1) */
        0x95, 0x03,                     /*   REPORT_COUNT (3) */
        0x81, 0x02,                     /*   INPUT (Data,Var,Abs) */
        0x75, 0x05,                     /*   REPORT_SIZE (5) */
        0x95, 0x01,                     /*   REPORT_COUNT (1) */
        0x81, 0x03,                     /*   INPUT (Cnst,Var,Abs) - 5-bit pad */

        /* Feature Report ID 2: Device Capabilities */
        0x05, 0x0D,                     /*   USAGE_PAGE (Digitizers) */
        0x85, PTP_REPORT_ID_DEVICE_CAPS,/*   REPORT_ID (2) */
        0x09, 0x55,                     /*   USAGE (Contact Count Maximum) */
        0x15, 0x00,                     /*   LOGICAL_MINIMUM (0) */
        0x25, 0x0F,                     /*   LOGICAL_MAXIMUM (15) */
        0x75, 0x04,                     /*   REPORT_SIZE (4) */
        0x95, 0x01,                     /*   REPORT_COUNT (1) */
        0xB1, 0x02,                     /*   FEATURE (Data,Var,Abs) */
        0x09, 0x59,                     /*   USAGE (Pad Type / Button Type) */
        0x15, 0x00,                     /*   LOGICAL_MINIMUM (0) */
        0x25, 0x02,                     /*   LOGICAL_MAXIMUM (2) */
        0x75, 0x04,                     /*   REPORT_SIZE (4) */
        0x95, 0x01,                     /*   REPORT_COUNT (1) */
        0xB1, 0x02,                     /*   FEATURE (Data,Var,Abs) */

        /* Feature Report ID 5: THQA Certification Blob (256 bytes) */
        0x06, 0x00, 0xFF,               /*   USAGE_PAGE (Vendor Defined 0xFF00) */
        0x09, 0xC5,                     /*   USAGE (0xC5) */
        0x85, PTP_REPORT_ID_THQA_CERT,  /*   REPORT_ID (5) */
        0x15, 0x00,                     /*   LOGICAL_MINIMUM (0) */
        0x26, 0xFF, 0x00,               /*   LOGICAL_MAXIMUM (255) */
        0x75, 0x08,                     /*   REPORT_SIZE (8) */
        0x96, 0x00, 0x01,               /*   REPORT_COUNT (256) */
        0xB1, 0x02,                     /*   FEATURE (Data,Var,Abs) */
    0xC0,                               /* END_COLLECTION (Touch Pad) */

    /* Top-Level Collection 2: Device Configuration */
    0x05, 0x0D,                         /* USAGE_PAGE (Digitizers) */
    0x09, 0x0E,                         /* USAGE (Device Configuration) */
    0xA1, 0x01,                         /* COLLECTION (Application) */
        /* Feature Report ID 3: Input Mode */
        0x85, PTP_REPORT_ID_INPUT_MODE, /*   REPORT_ID (3) */
        0x09, 0x22,                     /*   USAGE (Finger) */
        0xA1, 0x02,                     /*   COLLECTION (Logical) */
            0x09, 0x52,                 /*     USAGE (Input Mode) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x25, 0x0A,                 /*     LOGICAL_MAXIMUM (10) */
            0x75, 0x08,                 /*     REPORT_SIZE (8) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0xB1, 0x02,                 /*     FEATURE (Data,Var,Abs) */
        0xC0,                           /*   END_COLLECTION */

        /* Feature Report ID 4: Selective Reporting */
        0x85, PTP_REPORT_ID_SELECTIVE_REPORT, /* REPORT_ID (4) */
        0x09, 0x22,                     /*   USAGE (Finger) */
        0xA1, 0x02,                     /*   COLLECTION (Logical) */
            0x09, 0x57,                 /*     USAGE (Surface Switch) */
            0x09, 0x58,                 /*     USAGE (Button Switch) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x25, 0x01,                 /*     LOGICAL_MAXIMUM (1) */
            0x75, 0x01,                 /*     REPORT_SIZE (1) */
            0x95, 0x02,                 /*     REPORT_COUNT (2) */
            0xB1, 0x02,                 /*     FEATURE (Data,Var,Abs) */
            0x75, 0x06,                 /*     REPORT_SIZE (6) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0xB1, 0x03,                 /*     FEATURE (Cnst,Var,Abs) */
        0xC0,                           /*   END_COLLECTION */
    0xC0,                               /* END_COLLECTION (Device Configuration) */

    /* Top-Level Collection 3: Standard HID Mouse (discrete Left/Right buttons & fallback) */
    0x05, 0x01,                         /* USAGE_PAGE (Generic Desktop) */
    0x09, 0x02,                         /* USAGE (Mouse) */
    0xA1, 0x01,                         /* COLLECTION (Application) */
        0x85, PTP_REPORT_ID_MOUSE,      /*   REPORT_ID (6) */
        0x09, 0x01,                     /*   USAGE (Pointer) */
        0xA1, 0x00,                     /*   COLLECTION (Physical) */
            0x05, 0x09,                 /*     USAGE_PAGE (Button) */
            0x19, 0x01,                 /*     USAGE_MINIMUM (Button 1 - Left) */
            0x29, 0x02,                 /*     USAGE_MAXIMUM (Button 2 - Right) */
            0x15, 0x00,                 /*     LOGICAL_MINIMUM (0) */
            0x25, 0x01,                 /*     LOGICAL_MAXIMUM (1) */
            0x75, 0x01,                 /*     REPORT_SIZE (1) */
            0x95, 0x02,                 /*     REPORT_COUNT (2) */
            0x81, 0x02,                 /*     INPUT (Data,Var,Abs) */
            0x75, 0x06,                 /*     REPORT_SIZE (6) */
            0x95, 0x01,                 /*     REPORT_COUNT (1) */
            0x81, 0x03,                 /*     INPUT (Cnst,Var,Abs) - 6-bit pad */

            0x05, 0x01,                 /*     USAGE_PAGE (Generic Desktop) */
            0x09, 0x30,                 /*     USAGE (X) */
            0x09, 0x31,                 /*     USAGE (Y) */
            0x15, 0x81,                 /*     LOGICAL_MINIMUM (-127) */
            0x25, 0x7F,                 /*     LOGICAL_MAXIMUM (127) */
            0x75, 0x08,                 /*     REPORT_SIZE (8) */
            0x95, 0x02,                 /*     REPORT_COUNT (2) */
            0x81, 0x06,                 /*     INPUT (Data,Var,Rel) */
        0xC0,                           /*   END_COLLECTION (Pointer) */
    0xC0                                /* END_COLLECTION (Mouse) */
};

/*
 * Standard 256-byte default THQA certification blob specified in Microsoft's
 * Windows Precision Touchpad Implementation Guide.
 */
static const UCHAR g_PtpDefaultThqaBlob[256] = {
    0xFC, 0x28, 0xFE, 0x84, 0x40, 0xCB, 0x9A, 0x87, 0x0D, 0xBE, 0x57, 0x3C, 0xB6, 0x70, 0x09, 0x88,
    0x07, 0x97, 0x2D, 0x2B, 0xE3, 0x38, 0x34, 0xB6, 0x6C, 0xED, 0xB0, 0xF7, 0xE5, 0x9C, 0xF6, 0xC2,
    0x2E, 0x84, 0x1B, 0xE8, 0xB4, 0x51, 0x78, 0x43, 0x1F, 0x28, 0x4B, 0x7C, 0x2D, 0x53, 0xAF, 0xFC,
    0x47, 0x70, 0xD0, 0x6D, 0x77, 0xBA, 0x1A, 0xD2, 0xAF, 0xB6, 0x3D, 0xF8, 0x5C, 0x3E, 0xDC, 0xDB,
    0xAF, 0x43, 0xDF, 0x6E, 0x9E, 0x8E, 0x9E, 0x18, 0xBF, 0x73, 0xE6, 0x4E, 0x69, 0xB4, 0x6C, 0xAB,
    0xED, 0x5B, 0x8B, 0x82, 0x5B, 0x81, 0xFF, 0x1D, 0xF2, 0xAF, 0x4D, 0x4E, 0xB7, 0x2E, 0xC6, 0x3F,
    0xC2, 0xFA, 0x8F, 0x48, 0x1F, 0xD3, 0xFA, 0x21, 0x53, 0x68, 0x5A, 0x3E, 0x63, 0x86, 0x5D, 0x72,
    0x5B, 0x29, 0x49, 0x36, 0xF5, 0x3D, 0x59, 0xD8, 0xCD, 0xA1, 0xA7, 0x99, 0x37, 0xF3, 0x29, 0xCD,
    0xF3, 0x21, 0x66, 0x5D, 0x94, 0xD7, 0x59, 0x6D, 0x6B, 0x55, 0xEF, 0x33, 0x7E, 0x58, 0xFF, 0x05,
    0xCE, 0x83, 0xAD, 0x8D, 0x67, 0x40, 0x3B, 0xA8, 0x30, 0x3E, 0x13, 0x00, 0x37, 0x55, 0x46, 0x02,
    0x6A, 0xCD, 0x76, 0x6D, 0xF6, 0x40, 0x48, 0xF0, 0x95, 0x7D, 0x3B, 0x38, 0x9E, 0x51, 0x96, 0x97,
    0xE8, 0xCD, 0xD1, 0x49, 0x35, 0xF8, 0x41, 0x74, 0x85, 0x93, 0xBD, 0x92, 0x52, 0x37, 0xC9, 0x3E,
    0xE2, 0xEC, 0x74, 0x96, 0xFA, 0x37, 0xC8, 0x73, 0x68, 0x28, 0xCD, 0x2C, 0x59, 0xFD, 0x0E, 0x42,
    0xDC, 0xFC, 0xB8, 0xE1, 0x52, 0x5C, 0xB5, 0x98, 0x2C, 0x6F, 0x39, 0x18, 0x6C, 0x69, 0x82, 0xE0,
    0xC2, 0x5C, 0xE7, 0x24, 0x30, 0xC1, 0x86, 0x6A, 0x15, 0xD5, 0xA8, 0xF8, 0xBC, 0x21, 0x3D, 0x81,
    0x39, 0xA8, 0xFC, 0x04, 0x33, 0xD2, 0xDD, 0x34, 0xF3, 0x32, 0x4C, 0x32, 0x9A, 0x64, 0xF1, 0x4B
};
