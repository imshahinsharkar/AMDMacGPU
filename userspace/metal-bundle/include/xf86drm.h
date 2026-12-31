/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 *
 * Minimal xf86drm.h compatibility header for Mesa RADV on Darwin,
 * backed by libamdmacgpu_metal_bridge (AMDGPUBringupUserClient).
 */

#ifndef XF86DRM_H
#define XF86DRM_H

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LIBDRM_DARWIN_SHIM          1
#define AMDGPU_DARWIN_RENDER_NODE   "/dev/dri/renderD128"
#define AMDGPU_DARWIN_LIVE_FD       1024

#define DRM_NODE_PRIMARY            0
#define DRM_NODE_CONTROL            1
#define DRM_NODE_RENDER             2
#define DRM_NODE_MAX                3

#define DRM_BUS_PCI                 0
#define DRM_DEVICE_GET_PCI_REVISION (1u << 0)

typedef struct _drmVersion {
    int   version_major;
    int   version_minor;
    int   version_patchlevel;
    int   name_len;
    char *name;
    int   date_len;
    char *date;
    int   desc_len;
    char *desc;
} drmVersion, *drmVersionPtr;

typedef struct _drmPciBusInfo {
    uint16_t domain;
    uint8_t  bus;
    uint8_t  dev;
    uint8_t  func;
} drmPciBusInfo, *drmPciBusInfoPtr;

typedef struct _drmPciDeviceInfo {
    uint16_t vendor_id;
    uint16_t device_id;
    uint16_t subvendor_id;
    uint16_t subdevice_id;
    uint8_t  revision_id;
} drmPciDeviceInfo, *drmPciDeviceInfoPtr;

typedef struct _drmDevice {
    char **nodes;
    int    available_nodes;
    int    bustype;
    union {
        drmPciBusInfoPtr pci;
    } businfo;
    union {
        drmPciDeviceInfoPtr pci;
    } deviceinfo;
} drmDevice, *drmDevicePtr;

drmVersionPtr drmGetVersion(int fd);
void          drmFreeVersion(drmVersionPtr v);

int  drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices);
void drmFreeDevices(drmDevicePtr devices[], int count);

int  drmIoctl(int fd, unsigned long request, void *arg);

/* Darwin helpers for bypassing Linux /dev/dri/renderD* open()/close() */
int  drmDarwinOpenRenderNode(const char *path);
int  drmDarwinCloseRenderNode(int fd);

/* DRM capability and syncobj API.
 * Darwin has no DRM syncobj support. These mirror the libdrm signatures used by
 * Mesa and report -ENOTSUP; drmGetCap reports 0 so timeline syncobjs are treated
 * as unsupported. DRM_CAP_* values match upstream include/uapi/drm/drm.h. */
#define DRM_CAP_SYNCOBJ           0x13
#define DRM_CAP_SYNCOBJ_TIMELINE  0x14

static inline int drmGetCap(int fd, uint64_t capability, uint64_t *value) {
    (void)fd; (void)capability;
    if (value) *value = 0;
    return -ENOTSUP;
}
static inline int drmSyncobjCreate(int fd, uint32_t flags, uint32_t *handle) {
    (void)fd; (void)flags; (void)handle; return -ENOTSUP;
}
static inline int drmSyncobjDestroy(int fd, uint32_t handle) {
    (void)fd; (void)handle; return -ENOTSUP;
}
static inline int drmSyncobjHandleToFD(int fd, uint32_t handle, int *obj_fd) {
    (void)fd; (void)handle; (void)obj_fd; return -ENOTSUP;
}
static inline int drmSyncobjFDToHandle(int fd, int obj_fd, uint32_t *handle) {
    (void)fd; (void)obj_fd; (void)handle; return -ENOTSUP;
}
static inline int drmSyncobjImportSyncFile(int fd, uint32_t handle, int sync_file_fd) {
    (void)fd; (void)handle; (void)sync_file_fd; return -ENOTSUP;
}
static inline int drmSyncobjExportSyncFile(int fd, uint32_t handle, int *sync_file_fd) {
    (void)fd; (void)handle; (void)sync_file_fd; return -ENOTSUP;
}
static inline int drmSyncobjWait(int fd, uint32_t *handles, unsigned num_handles,
                                 int64_t timeout_nsec, unsigned flags,
                                 uint32_t *first_signaled) {
    (void)fd; (void)handles; (void)num_handles; (void)timeout_nsec;
    (void)flags; (void)first_signaled; return -ENOTSUP;
}
static inline int drmSyncobjReset(int fd, const uint32_t *handles, uint32_t handle_count) {
    (void)fd; (void)handles; (void)handle_count; return -ENOTSUP;
}
static inline int drmSyncobjSignal(int fd, const uint32_t *handles, uint32_t handle_count) {
    (void)fd; (void)handles; (void)handle_count; return -ENOTSUP;
}
static inline int drmSyncobjTimelineSignal(int fd, const uint32_t *handles,
                                           uint64_t *points, uint32_t handle_count) {
    (void)fd; (void)handles; (void)points; (void)handle_count; return -ENOTSUP;
}
static inline int drmSyncobjTimelineWait(int fd, uint32_t *handles, uint64_t *points,
                                         unsigned num_handles, int64_t timeout_nsec,
                                         unsigned flags, uint32_t *first_signaled) {
    (void)fd; (void)handles; (void)points; (void)num_handles;
    (void)timeout_nsec; (void)flags; (void)first_signaled; return -ENOTSUP;
}
static inline int drmSyncobjQuery2(int fd, uint32_t *handles, uint64_t *points,
                                   uint32_t handle_count, uint32_t flags) {
    (void)fd; (void)handles; (void)points; (void)handle_count; (void)flags; return -ENOTSUP;
}
static inline int drmSyncobjTransfer(int fd, uint32_t dst_handle, uint64_t dst_point,
                                     uint32_t src_handle, uint64_t src_point, uint32_t flags) {
    (void)fd; (void)dst_handle; (void)dst_point; (void)src_handle; (void)src_point;
    (void)flags; return -ENOTSUP;
}

#ifdef __cplusplus
}
#endif

#endif /* XF86DRM_H */
