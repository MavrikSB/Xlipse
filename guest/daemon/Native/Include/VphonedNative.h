// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <spawn.h>
#include <sys/types.h>
#ifdef __OBJC__
#import <Foundation/Foundation.h>
#endif

int vp_spawn(pid_t * _Nullable pid, const char * _Nonnull path,
    const posix_spawn_file_actions_t _Nullable * _Nullable actions,
    const posix_spawnattr_t _Nullable * _Nullable attributes,
    char * _Nullable const argv[_Nonnull], char * _Nullable const envp[_Nullable]) __asm__("_posix_spawn");
int vp_spawn_file_actions_init(posix_spawn_file_actions_t _Nullable * _Nonnull actions)
    __asm__("_posix_spawn_file_actions_init");
int vp_spawn_file_actions_destroy(posix_spawn_file_actions_t _Nullable * _Nonnull actions)
    __asm__("_posix_spawn_file_actions_destroy");
int vp_spawn_file_actions_addclose(posix_spawn_file_actions_t _Nullable * _Nonnull actions, int descriptor)
    __asm__("_posix_spawn_file_actions_addclose");
int vp_spawn_file_actions_adddup2(posix_spawn_file_actions_t _Nullable * _Nonnull actions, int descriptor, int target)
    __asm__("_posix_spawn_file_actions_adddup2");
int vp_spawn_file_actions_addopen(posix_spawn_file_actions_t _Nullable * _Nonnull actions, int descriptor,
    const char * _Nonnull path, int flags, mode_t mode) __asm__("_posix_spawn_file_actions_addopen");
int vp_spawnattr_init(posix_spawnattr_t _Nullable * _Nonnull attributes) __asm__("_posix_spawnattr_init");
int vp_spawnattr_destroy(posix_spawnattr_t _Nullable * _Nonnull attributes) __asm__("_posix_spawnattr_destroy");
int vp_spawnattr_setflags(posix_spawnattr_t _Nullable * _Nonnull attributes, short flags)
    __asm__("_posix_spawnattr_setflags");
int vp_execv(const char * _Nonnull path, char * _Nullable const argv[_Nonnull]) __asm__("_execv");

char * _Null_unspecified vp_sign_app_for_install(const char * _Null_unspecified appPath, const char * _Null_unspecified certificatePath);
void vp_native_bootstrap_cached_binary(void);
void vp_native_confirm_cached_binary(void);
int vp_native_process_mode(void);
int vp_native_run_proxy(void);
int vp_native_watch_proxy(void);

int vp_vsock_listen(uint32_t port, int backlog);

void vp_session_detach(void);

int vp_session_exec(void);

int vp_spawn_collect(const char * _Nonnull path, const char * _Nullable const * _Nonnull argv,
                     const char * _Nullable input, int * _Nonnull status,
                     char * _Nullable * _Nonnull output, char * _Nullable * _Nonnull errors);

typedef void (*vp_line_callback_t)(const char * _Nonnull line, bool is_stderr,
                                   void * _Nullable context);

int vp_spawn_collect_lines(const char * _Nonnull path, const char * _Nullable const * _Nonnull argv,
                           const char * _Nullable input, int * _Nonnull status,
                           char * _Nullable * _Nonnull output, char * _Nullable * _Nonnull errors,
                           vp_line_callback_t _Nullable on_line, void * _Nullable context);

int vp_session_open(const char * _Nullable program, int columns, int rows, pid_t * _Nonnull pid);

void vp_session_resize(int master, int columns, int rows);

int vp_session_close(int master, pid_t pid, double grace);

char * _Nullable vp_session_evaluate(const char * _Nonnull source, double timeout, int * _Nonnull status);
void vp_vcam_start(void);
void vp_homepod_display_start(void);
bool vp_homepod_display_is_configured(void);
char * _Null_unspecified vp_homepod_display_copy_json(void);
bool vp_homepod_debug_available(void);
char * _Null_unspecified vp_homepod_debug_copy_json(const char * _Null_unspecified operation, const char * _Null_unspecified arguments_json);

bool vp_homeview_distance_available(void);
char * _Null_unspecified vp_homeview_distance_copy_json(const char * _Null_unspecified mode);

bool vp_visionos_immersion_available(void);
char * _Null_unspecified vp_visionos_immersion_copy_json(double level, bool apply);

char * _Null_unspecified vp_benchmark_copy_json(const char * _Null_unspecified profile);

bool vp_hid_load(void);
void vp_touchscreen_start(void);
void vp_ios16_touchscreen_start(void);
void vp_ios16_keybagless_ui_start(void);
bool vp_hid_keyboard_hold(uint16_t page, uint16_t usage, bool down);

void vp_hid_touch2(int phase, double x1, double y1, double x2, double y2);

void vp_hid_touch_edge(int phase, double x, double y, int edge);

bool vp_screen_undim(void);
void vp_tap_to_wake_start(void (* _Nonnull touched)(void));
bool vp_device_pose_set(int deviceOrientation, int hingeState, int tabletopPose);
int vp_display_swap(double position, double durationSeconds, int deviceOrientation, int profileOverride,
                    double timeoutSeconds);
void vp_device_orientation_publish(int deviceOrientation);
bool vp_devicehub_is_foldable(void);
bool vp_core_motion_hinge(void);

int vp_system_halt(void);

int vp_clock_automatic(void);

int vp_clock_set_automatic(bool enabled);

int vp_clock_offer(double unixTime, double uncertainty);

typedef struct {
    int32_t pid;
    int32_t ppid;
    uint32_t uid;
    double start_time;
    double cpu_seconds;
    uint64_t footprint_bytes;
    uint64_t resident_bytes;
    bool has_task_info;
    uint8_t comm[17];
} VPProcessUsage;

bool vp_process_usage(int pid, VPProcessUsage * _Null_unspecified usage);

char * _Null_unspecified vp_usb_set_serial(const char * _Null_unspecified serial, bool force, bool * _Null_unspecified changed);

char * _Null_unspecified vp_usb_own_serial(void);

int vp_apfs_snapshot_list(const char * _Null_unspecified mount, char * _Null_unspecified * _Null_unspecified * _Null_unspecified names, int * _Null_unspecified count);
void vp_apfs_snapshot_names_free(char * _Null_unspecified * _Null_unspecified names, int count);

int vp_apfs_snapshot_parse(const char * _Null_unspecified buffer, size_t size, int entries, char * _Null_unspecified * _Null_unspecified * _Null_unspecified names, int * _Null_unspecified count, int * _Null_unspecified added);

int vp_apfs_snapshot_delete(const char * _Null_unspecified mount, const char * _Null_unspecified name);

char * _Null_unspecified vp_ls_register_system_app(const char * _Null_unspecified app_path, const char * _Null_unspecified container_path, char * _Null_unspecified * _Null_unspecified method);
char * _Null_unspecified vp_ls_system_app_state(const char * _Null_unspecified bundle_id);
char * _Null_unspecified vp_ls_unregister_system_app(const char * _Null_unspecified bundle_id, const char * _Null_unspecified app_path);

#ifdef __OBJC__
NSDictionary<NSString *, id> * _Nonnull vp_hid_input_devices(void);
NSDictionary * _Null_unspecified vp_gyro_get(void);
BOOL vp_gyro_set(double x, double y, double z, bool enabled);
NSDictionary * _Nonnull vp_accelerometer_get(void);
BOOL vp_accelerometer_set_orientation(NSString * _Nonnull spec);
NSDictionary * _Nonnull vp_hinge_get(void);
bool vp_devicehub_controls_start(void (^_Nonnull handler)(NSDictionary * _Nonnull control));
void vp_hinge_reading_publish(double angleDegrees, int hingeState);
bool vp_device_tree_has_property(const char * _Nonnull path, const char * _Nonnull name);

NSArray * _Nonnull vp_display_probe(void);
NSDictionary<NSString *, id> * _Nonnull vp_display_modes(void);
NSDictionary<NSString *, id> * _Nonnull vp_display_layout(void);
NSDictionary<NSString *, id> * _Nonnull vp_display_layout_for_application(NSString * _Nonnull bundle);
NSDictionary<NSString *, id> * _Nonnull vp_display_capture_active(void);
NSDictionary<NSString *, id> * _Nonnull vp_external_display_status(void);
NSDictionary<NSString *, id> * _Nonnull vp_external_display_diagnostics(void);
NSDictionary<NSString *, id> * _Nonnull vp_external_display_configure(BOOL enabled, NSInteger width, NSInteger height);
NSData * _Nullable vp_external_display_frame(NSString * _Nullable * _Nullable error);
NSDictionary<NSString *, id> * _Nonnull vp_device_pose_get(void);
BOOL vp_hinge_set(double angleDegrees, int orientation);
bool vp_hinge_note(double angleDegrees);
BOOL vp_hinge_sweep(double targetDegrees, double durationMs, int profile, int orientation);
NSDictionary * _Null_unspecified vp_attitude_get(void);
NSDictionary * _Null_unspecified vp_cellular_get(void);
int vp_cellular_set(int expected, bool enabled, NSString * _Nonnull line1, NSString * _Nonnull line2, int dataLine, int voiceLine, bool firstOn, bool secondOn, NSString * _Nonnull carrier1, NSString * _Nonnull carrier2);
NSDictionary * _Null_unspecified vp_altimeter_get(void);
BOOL vp_altimeter_set(double pressure, bool enabled);
NSDictionary * _Null_unspecified vp_vector_get(bool magnetic);
BOOL vp_vector_set(bool magnetic, double x, double y, double z, bool enabled);
BOOL vp_attitude_set(double roll, double pitch, double yaw, bool enabled);

NSDictionary * _Null_unspecified vp_ax_hierarchy(int pid, int maxElements, int maxDepth, int timeoutMS);

NSString * _Nullable vp_icli_ax_elements(int pid, int maxElements);
NSString * _Nullable vp_icli_ax_element_at(int pid, double x, double y);

NSDictionary * _Null_unspecified vp_ax_element(int pid, NSDictionary * _Null_unspecified selector, NSDictionary * _Null_unspecified operation);

NSDictionary * _Null_unspecified vp_ax_settings_get(NSString * _Null_unspecified feature);
NSDictionary * _Null_unspecified vp_ax_settings_set(NSString * _Null_unspecified feature, id _Null_unspecified value);

NSDictionary * _Null_unspecified vp_network_ipv4_get(NSString * _Null_unspecified interface, NSString * _Null_unspecified * _Null_unspecified error);

NSDictionary * _Null_unspecified vp_network_ipv4_set(NSString * _Null_unspecified interface, NSDictionary * _Null_unspecified params, NSString * _Null_unspecified * _Null_unspecified error);

NSDictionary * _Null_unspecified vp_network_hostname_get(NSString * _Null_unspecified * _Null_unspecified error);

NSDictionary * _Null_unspecified vp_network_hostname_set(NSString * _Null_unspecified name, NSString * _Null_unspecified * _Null_unspecified error);

BOOL vp_preferences_apply(NSString * _Null_unspecified * _Null_unspecified error);
#endif

void idroid_dns_bridge_start(void);
void idroid_location_bridge_start(void);
void idroid_cellular_bridge_start(void);
void idroid_host_bridge_start(void);
int idroid_orientation_helper_main(const char * _Nonnull what);
