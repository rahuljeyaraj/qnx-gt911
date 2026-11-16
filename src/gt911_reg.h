/*
 * SPDX-FileCopyrightText: 2026 Rahul Jeyaraj
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * GT911 registers and fields, from the GT911 Programming Guide (PG),
 * section 3. Registers are 8 bits wide with 16-bit addresses, sent on I2C
 * high byte first (PG section 2). Values that span two registers are
 * stored low byte first.
 */

#ifndef GT911_REG_H
#define GT911_REG_H

/*
 * 7-bit I2C addresses. The chip picks one at every power-on or reset from
 * the level of INT while RESET is released (PG sections 1 and 4.2).
 */
#define GT911_ADDR_LOW	0x5d /* INT low */
#define GT911_ADDR_HIGH 0x14 /* INT high */

/* Real-time commands (PG section 3.1). */
#define GT911_REG_COMMAND 0x8040
/*
 * The chip clears ESD_Check when it initialises. The host writes
 * GT911_ESD_ARMED once and reads it back now and then: 0 means the chip
 * has re-initialised itself.
 */
#define GT911_REG_ESD_CHECK	0x8041
#define GT911_ESD_ARMED		0xaa
#define GT911_REG_COMMAND_CHECK 0x8046

/*
 * Configuration (PG sections 3.2 and 4.4): GT911_CFG_LEN bytes from
 * GT911_CFG_FIRST to GT911_CFG_LAST, then a checksum over them, then a
 * flag the host sets to 1 so that the chip takes a new configuration.
 */
#define GT911_REG_CFG_VERSION 0x8047 /* 'A'..'Z' */
#define GT911_REG_X_MAX	      0x8048 /* 2 bytes */
#define GT911_REG_Y_MAX	      0x804a /* 2 bytes */
#define GT911_REG_TOUCH_NUM   0x804c
#define GT911_TOUCH_NUM_MASK  0x0f   /* 1..5 points */
#define GT911_REG_SW1	      0x804d /* Module_Switch1 */
#define GT911_SW1_Y2Y	      0x80   /* Y axis reversed */
#define GT911_SW1_X2X	      0x40   /* X axis reversed */
#define GT911_SW1_X2Y	      0x08   /* X and Y axes swapped */
#define GT911_SW1_INT_MASK    0x03   /* INT trigger: */
#define GT911_SW1_INT_RISING  0	     /* rising edge */
#define GT911_SW1_INT_FALLING 1	     /* falling edge */
#define GT911_SW1_INT_LOW     2	     /* low level */
#define GT911_SW1_INT_HIGH    3	     /* high level */
#define GT911_REG_CFG_CHKSUM  0x80ff
#define GT911_REG_CFG_FRESH   0x8100
#define GT911_CFG_FIRST	      GT911_REG_CFG_VERSION
#define GT911_CFG_LAST	      0x80fe
#define GT911_CFG_LEN	      (GT911_CFG_LAST - GT911_CFG_FIRST + 1)

/* Identification (PG section 3.3), GT911_ID_LEN bytes. */
#define GT911_REG_PRODUCT_ID 0x8140 /* 4 ASCII bytes: "911" and a NUL */
#define GT911_PRODUCT_ID_LEN 4
#define GT911_REG_FW_VERSION 0x8144 /* 2 bytes */
#define GT911_REG_X_RES	     0x8146 /* 2 bytes */
#define GT911_REG_Y_RES	     0x8148 /* 2 bytes */
#define GT911_REG_VENDOR_ID  0x814a
#define GT911_ID_LEN	     14

/*
 * Coordinate report (PG section 3.3): a status byte, then
 * GT911_POINT_LEN bytes for each point. The host writes 0 to the status
 * byte once it has read the report.
 */
#define GT911_REG_STATUS      0x814e
#define GT911_STATUS_READY    0x80 /* the report is valid */
#define GT911_STATUS_LARGE    0x40 /* large touch, such as a palm */
#define GT911_STATUS_KEY      0x10 /* a touch key is pressed */
#define GT911_STATUS_NUM_MASK 0x0f /* number of points */
#define GT911_REG_POINT	      0x814f
#define GT911_POINT_LEN	      8
#define GT911_POINT_ID	      0 /* byte offsets in a point: track ID */
#define GT911_POINT_X	      1 /* 2 bytes */
#define GT911_POINT_Y	      3 /* 2 bytes */
#define GT911_POINT_SIZE      5 /* 2 bytes */
#define GT911_MAX_POINTS      5
#define GT911_REPORT_LEN      (1 + GT911_MAX_POINTS * GT911_POINT_LEN)

#endif /* GT911_REG_H */
