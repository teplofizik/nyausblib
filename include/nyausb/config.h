/*
 * nyausb - portable USB device logic
 *
 * Compile-time configuration.
 *
 * All limits can be overridden by the application (compile definitions or
 * a custom header selected with NYAUSB_CONFIG_HEADER). Keep the defaults
 * small enough for a simple device on a small MCU; larger values can be set
 * for 32-bit targets.
 */
#ifndef NYAUSB_CONFIG_H
#define NYAUSB_CONFIG_H

#ifdef NYAUSB_CONFIG_HEADER
#include NYAUSB_CONFIG_HEADER
#endif

/* Maximum number of functions in one device. */
#ifndef NYAUSB_MAX_FUNCTIONS
#define NYAUSB_MAX_FUNCTIONS 4
#endif

/*
 * Maximum number of distinct interface numbers in one configuration.
 * Alternate settings of the same interface do not count as separate
 * interfaces here, but they do consume descriptor buffer space and, if they
 * have endpoints, endpoint slots.
 */
#ifndef NYAUSB_MAX_INTERFACES
#define NYAUSB_MAX_INTERFACES 6
#endif

/*
 * Maximum number of non-control endpoint descriptors across the whole
 * configuration, including endpoints of alternate settings. Endpoint 0 is
 * handled separately and does not consume a slot.
 */
#ifndef NYAUSB_MAX_ENDPOINTS
#define NYAUSB_MAX_ENDPOINTS 8
#endif

/* Maximum number of string descriptors (index 1..N; index 0 is language). */
#ifndef NYAUSB_MAX_STRINGS
#define NYAUSB_MAX_STRINGS 8
#endif

/* RAM buffer for the generated configuration descriptor. */
#ifndef NYAUSB_CONFIG_DESC_MAX
#define NYAUSB_CONFIG_DESC_MAX 256
#endif

/* Maximum size of an EP0 data packet (full speed: 8, 16, 32 or 64). */
#ifndef NYAUSB_EP0_PACKET_MAX
#define NYAUSB_EP0_PACKET_MAX 64
#endif

/* CDC-ACM function buffers (rx/tx ring buffers; each must be >= 64). */
#ifndef NYAUSB_CDC_ACM_RX_BUFFER_SIZE
#define NYAUSB_CDC_ACM_RX_BUFFER_SIZE 128
#endif
#ifndef NYAUSB_CDC_ACM_TX_BUFFER_SIZE
#define NYAUSB_CDC_ACM_TX_BUFFER_SIZE 128
#endif

/* HID function buffers: control data stage, interrupt IN and OUT staging. */
#ifndef NYAUSB_HID_CTRL_BUFFER_SIZE
#define NYAUSB_HID_CTRL_BUFFER_SIZE 64
#endif
#ifndef NYAUSB_HID_IN_BUFFER_SIZE
#define NYAUSB_HID_IN_BUFFER_SIZE 64
#endif
#ifndef NYAUSB_HID_OUT_BUFFER_SIZE
#define NYAUSB_HID_OUT_BUFFER_SIZE 64
#endif

/* Audio function per-direction ISO packet buffer (bytes). */
#ifndef NYAUSB_AUDIO_MAX_PACKET
#define NYAUSB_AUDIO_MAX_PACKET 192
#endif

/* RNDIS function buffers. */
#ifndef NYAUSB_RNDIS_FRAME_MAX
#define NYAUSB_RNDIS_FRAME_MAX 1514
#endif
#ifndef NYAUSB_RNDIS_BUFFER_SIZE
#define NYAUSB_RNDIS_BUFFER_SIZE 1600
#endif
#ifndef NYAUSB_RNDIS_CTRL_BUFFER_SIZE
#define NYAUSB_RNDIS_CTRL_BUFFER_SIZE 512
#endif

/* CDC-NCM function buffers. */
#ifndef NYAUSB_NCM_FRAME_MAX
#define NYAUSB_NCM_FRAME_MAX 1514
#endif
#ifndef NYAUSB_NCM_IN_NTB_MAX
#define NYAUSB_NCM_IN_NTB_MAX 2048
#endif
#ifndef NYAUSB_NCM_OUT_NTB_MAX
#define NYAUSB_NCM_OUT_NTB_MAX 2048
#endif
#ifndef NYAUSB_NCM_CTRL_BUFFER_SIZE
#define NYAUSB_NCM_CTRL_BUFFER_SIZE 32
#endif
#ifndef NYAUSB_NCM_REPLY_SIZE
#define NYAUSB_NCM_REPLY_SIZE 28
#endif
#define NYAUSB_NCM_NOTIFY_SIZE 16u
#define NYAUSB_NCM_MAX_DATAGRAMS 15u

/* CDC-ECM function buffers. */
#ifndef NYAUSB_ECM_FRAME_MAX
#define NYAUSB_ECM_FRAME_MAX 1514
#endif
#define NYAUSB_ECM_NOTIFY_SIZE 16u

#endif /* NYAUSB_CONFIG_H */
