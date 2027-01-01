// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.res.Configuration;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Bundle;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.View;
import android.view.WindowInsets;
import android.view.WindowInsetsController;
import android.view.WindowManager;
import android.window.BackEvent;
import android.window.OnBackAnimationCallback;
import android.window.OnBackInvokedDispatcher;

import dev.idroid.panel.ui.Floating;

public class MainActivity extends Activity {
    static final String ACTION_MAC_RESTARTED = "dev.idroid.panel.MAC_RESTARTED";
    private static final long IMMERSIVE_REHIDE_DELAY_MS = 500;

    private static final String ACTION_OPLUS_PENCIL_DOUBLE_CLICK = "com.oplus.ipemanager.action.PENCIL_DOUBLE_CLICK";
    private static final String ACTION_OPLUS_PENCIL_SINGLE_CLICK = "com.oplus.ipemanager.action.PENCIL_SINGLE_CLICK";
    private static final String PERM_OPLUS_PENCIL_DOUBLE_CLICK = "com.oplus.ipemanager.permission.receiver.DOUBLE_CLICK";

    private boolean oplusStylusRegistered;
    private final android.content.BroadcastReceiver oplusStylusReceiver = new android.content.BroadcastReceiver() {
        @Override public void onReceive(android.content.Context context, android.content.Intent intent) {
            if (intent == null || !resumed || !hasWindowFocus() || isInPictureInPictureMode() || panel == null) return;
            String action = intent.getAction();
            if (ACTION_OPLUS_PENCIL_DOUBLE_CLICK.equals(action)) {
                panel.onOplusStylusClick(true, null);
            } else if (ACTION_OPLUS_PENCIL_SINGLE_CLICK.equals(action)) {
                panel.onOplusStylusClick(false, intent.getStringExtra("action"));
            }
        }
    };

    private void registerOplusStylusReceiver() {
        if (oplusStylusRegistered || Device.current(this) != Device.PAD) return;
        android.content.IntentFilter filter = new android.content.IntentFilter();
        filter.addAction(ACTION_OPLUS_PENCIL_DOUBLE_CLICK);
        filter.addAction(ACTION_OPLUS_PENCIL_SINGLE_CLICK);
        try {
            if (Build.VERSION.SDK_INT >= 33) {
                registerReceiver(oplusStylusReceiver, filter, PERM_OPLUS_PENCIL_DOUBLE_CLICK, null,
                        android.content.Context.RECEIVER_EXPORTED);
            } else {
                registerReceiver(oplusStylusReceiver, filter, PERM_OPLUS_PENCIL_DOUBLE_CLICK, null);
            }
            oplusStylusRegistered = true;
        } catch (RuntimeException e) {
            android.util.Log.w("iDroid", "Cannot register OPLUS stylus receiver", e);
        }
    }

    private void unregisterOplusStylusReceiver() {
        if (!oplusStylusRegistered) return;
        oplusStylusRegistered = false;
        try {
            unregisterReceiver(oplusStylusReceiver);
        } catch (IllegalArgumentException ignored) {
        }
    }

    private final android.os.Handler volumeHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Gamepad gamepad = new Gamepad(volumeHandler);
    private PanelLink link;
    private MicLink mic;
    private boolean guestBooted;
    private final BluetoothPower bluetooth = new BluetoothPower(this);
    private MotionLink motionLink;
    private AudioLink sound;
    private CameraLink camera;
    private HapticLink haptics;
    private VolumeLink volume;
    private android.media.AudioManager audio;
    private int maxVolume;
    private float guestVolume = -1;
    private volatile float sentVolume = -1;
    private volatile long guestAt;
    private volatile int volumeAtHide = -1;
    private volatile boolean linkDecided;
    private volatile boolean muteReplay;
    private PanelView panel;
    private int appliedThemeMode = ThemePrefs.SYSTEM;
    private GuestQuickActions quickActions;
    private PerformanceOverlay performance;
    private HomeReady homeReady;
    private OrientationLockSync orientationLock;
    private int appliedOrientation = android.content.pm.ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
    private DisplayManager displayManager;
    private android.os.PowerManager powerManager;
    private Object thermalListener;
    private boolean powerSave;
    private int thermalStatus;
    private boolean hasSyncedRefresh;
    private int lastRefreshDisplayId;
    private float lastRefreshModeHz;
    private float lastRefreshLiveHz;
    private boolean lastRefreshCapped;
    private int lastDisplayRotationState = -1;
    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override public void onDisplayAdded(int displayId) { }
        @Override public void onDisplayRemoved(int displayId) { }
        @Override public void onDisplayChanged(int displayId) {
            if (panel == null) return;
            android.view.Display d = currentDisplay();
            if (d != null && d.getDisplayId() != displayId) return;
            syncDisplayRefreshRate(d);
            if (!mac && !watch) {
                int state = displayRotationState(d);
                if (state == -1 || state != lastDisplayRotationState) {
                    lastDisplayRotationState = state;
                    panel.syncRotation();
                }
            }
        }
    };

    private static int displayRotationState(android.view.Display d) {
        if (d == null) return -1;
        int rot = d.getRotation() & 3;
        android.view.Display.Mode mode = d.getMode();
        int natLand = (mode != null && mode.getPhysicalWidth() > 0 && mode.getPhysicalHeight() > 0)
                ? (mode.getPhysicalWidth() > mode.getPhysicalHeight() ? 1 : 0)
                : 2;
        return (rot << 2) | natLand;
    }

    @android.annotation.TargetApi(36)
    private void registerDisplayListenerApi36() {
        displayManager.registerDisplayListener(
                getMainExecutor(),
                DisplayManager.EVENT_TYPE_DISPLAY_CHANGED | DisplayManager.EVENT_TYPE_DISPLAY_REFRESH_RATE,
                displayListener);
    }

    @android.annotation.TargetApi(29)
    private void registerThermalListener() {
        if (powerManager == null) return;
        android.os.PowerManager.OnThermalStatusChangedListener l =
                new android.os.PowerManager.OnThermalStatusChangedListener() {
                    @Override
                    public void onThermalStatusChanged(int status) {
                        if (thermalListener != this) return;
                        thermalStatus = status;
                        syncDisplayRefreshRate();
                    }
                };
        powerManager.addThermalStatusListener(getMainExecutor(), l);
        thermalListener = l;
    }

    @android.annotation.TargetApi(29)
    private void unregisterThermalListener() {
        if (powerManager != null && thermalListener != null) {
            powerManager.removeThermalStatusListener(
                    (android.os.PowerManager.OnThermalStatusChangedListener) thermalListener);
        }
        thermalListener = null;
    }

    @android.annotation.TargetApi(29)
    private int currentThermalStatus() {
        return powerManager != null ? powerManager.getCurrentThermalStatus() : 0;
    }

    @android.annotation.TargetApi(29)
    private boolean isThermallyThrottled() {
        return thermalStatus >= android.os.PowerManager.THERMAL_STATUS_MODERATE;
    }

    private void refreshPowerState() {
        powerSave = powerManager != null && powerManager.isPowerSaveMode();
        thermalStatus = Build.VERSION.SDK_INT >= 29 ? currentThermalStatus() : 0;
    }

    private boolean isDisplayRateCapped() {
        return powerSave || (Build.VERSION.SDK_INT >= 29 && isThermallyThrottled());
    }

    @SuppressWarnings("deprecation")
    private android.view.Display currentDisplay() {
        if (external != null) {
            android.view.Display ext = external.activeDisplay();
            if (ext != null) return ext;
        }
        android.view.Display d = panel != null ? panel.getDisplay() : null;
        if (d != null) return d;
        if (Build.VERSION.SDK_INT >= 30) d = getDisplay();
        if (d != null) return d;
        WindowManager wm = getWindowManager();
        return wm != null ? wm.getDefaultDisplay() : null;
    }

    private void syncDisplayRefreshRate() {
        syncDisplayRefreshRate(currentDisplay());
    }

    private void syncDisplayRefreshRate(android.view.Display d) {
        if (d == null) return;
        android.view.Display.Mode mode = d.getMode();
        float modeHz = mode != null ? mode.getRefreshRate() : 0f;
        float liveHz = d.getRefreshRate();
        if (!(modeHz > 0f || liveHz > 0f)) return;
        int displayId = d.getDisplayId();
        boolean capped = isDisplayRateCapped();
        boolean unchanged = hasSyncedRefresh
                && displayId == lastRefreshDisplayId
                && Float.floatToIntBits(modeHz) == Float.floatToIntBits(lastRefreshModeHz)
                && Float.floatToIntBits(liveHz) == Float.floatToIntBits(lastRefreshLiveHz)
                && capped == lastRefreshCapped;
        if (unchanged && (capped || !(modeHz > 0f && liveHz >= 30f && liveHz < modeHz))) return;
        hasSyncedRefresh = true;
        lastRefreshDisplayId = displayId;
        lastRefreshModeHz = modeHz;
        lastRefreshLiveHz = liveHz;
        lastRefreshCapped = capped;
        DisplayLink.displayRefreshRate(displayId, modeHz, liveHz, capped);
    }

    private volatile Kernel.DisplayFailure displayedFailure;
    private boolean recreatingAfterRestart;
    private Kernel.EndListener end;
    private BootHelp bootHelp;
    private boolean tv;
    private boolean vision;
    private VisionKeyboard visionKeyboard;
    private boolean watch;
    private WatchTimerWake timerWake;
    private boolean mac;
    private android.widget.FrameLayout macRoot;
    private int lastDensityDpi;
    private MacControls macControls;
    private KeyboardCapture keyCapture;
    private TvControls tvControls;
    private ExternalDisplay external;
    private final ReturnKey returnKey = new ReturnKey();
    private final java.lang.ref.WeakReference<MainActivity> self = new java.lang.ref.WeakReference<>(this);
    private static java.lang.ref.WeakReference<MainActivity> visible;

    static MainActivity shown() {
        return visible == null ? null : visible.get();
    }

    boolean onScreen() {
        return resumed;
    }

    static void pressPipCrown() {
        MainActivity a = visible == null ? null : visible.get();
        if (!(a instanceof WatchActivity) || !a.isInPictureInPictureMode() || a.link == null) return;
        a.link.key(PanelLink.USAGE_HOME, true);
        a.link.key(PanelLink.USAGE_HOME, false);
    }

    static Activity window() {
        return visible == null ? null : visible.get();
    }

    static void closeTask() {
        MainActivity a = visible == null ? null : visible.get();
        if (a == null) return;
        a.runOnUiThread(() -> {
            if (!a.isFinishing() && !a.isDestroyed()) a.finishAndRemoveTask();
        });
    }

    private WatchCase watchCase;

    private android.view.View withWatchCase(PanelView panel) {
        android.widget.FrameLayout all = new android.widget.FrameLayout(this);
        all.addView(panel);
        all.addView(watchCase = new WatchCase(this, panel, () -> link));
        return this instanceof WatchActivity ? ((WatchActivity) this).withControls(all, performance) : all;
    }

    private android.view.View withMacControls(PanelView panel) {
        android.widget.FrameLayout all = new android.widget.FrameLayout(this);
        macRoot = all;
        all.addView(panel);
        external = new ExternalDisplay(this, panel, new ExternalDisplay.Host() {
            @Override
            public void onExternalDisplayChanged(boolean available, boolean active, String label) {
                if (macControls != null) macControls.setExternalDisplay(available, active, label);
                syncDisplayRefreshRate();
            }

            @Override
            public boolean onKey(KeyEvent event) {
                return macControls != null && macControls.handleKeyEvent(event);
            }

            @Override
            public boolean onPointer(android.view.MotionEvent event, int width, int height, boolean touch) {
                if (touch && !PanelView.isMouseEvent(event)
                        && panel.handleExternalTouch(event, width, height, true)) return true;
                return (!touch || PanelView.isMouseEvent(event)) && panel.handleMouseEvent(event, width, height, true);
            }

            @Override public void onBack() { }

            @Override
            public void onFocus(boolean focused) {
                syncKeyCapture();
                if (!focused) {
                    scheduleKeyRelease();
                    panel.cancelExternalTouches();
                    if (!panelHasFocus() && panel != null) panel.cancelTouches();
                }
            }
        });
        macControls = newMacControls();
        all.addView(macControls);
        keyCapture = new KeyboardCapture(this, (code, down) -> {
            if (macControls != null) macControls.handleRawKey(code, down);
        });
        return all;
    }

    private android.view.View withTvControls(PanelView panel, android.view.View content) {
        external = new ExternalDisplay(this, panel, new ExternalDisplay.Host() {
            @Override
            public void onExternalDisplayChanged(boolean available, boolean active, String label) {
                tvControls.setExternalDisplay(available, active, label);
                int orientation = active ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_USER
                        : android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
                if (getRequestedOrientation() != orientation) setRequestedOrientation(orientation);
                syncDisplayRefreshRate();
            }

            @Override
            public boolean onKey(KeyEvent event) {
                return MainActivity.this.dispatchKeyEvent(event);
            }

            @Override
            public boolean onPointer(android.view.MotionEvent event, int width, int height, boolean touch) {
                if (event.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD) && gamepad.touch(event)) return true;
                return touch ? panel.onTouchEvent(event) : gamepad.motion(event);
            }

            @Override
            public void onBack() {
                backUnseen();
            }

            @Override
            public void onFocus(boolean focused) {
                inputFocus(resumed && panelHasFocus());
                if (!panelHasFocus() && panel != null) panel.cancelTouches();
            }
        });
        tvControls = new TvControls(this, content, external::toggle, key -> {
            if (panel.showsIos()) panel.tvPress(key);
        });
        return tvControls;
    }

    private boolean panelHasFocus() {
        return hasWindowFocus() || (external != null && external.hasWindowFocus());
    }

    private MacControls newMacControls() {
        MacControls controls = new MacControls(this, () -> link, () -> GuestClipboard.macMenu(this));
        if (external != null) controls.setOnExternalToggle(external::toggle);
        controls.setOnBarChange(() -> syncPerformanceOverlay(isInPictureInPictureMode()));
        return controls;
    }

    private void syncGuestDisplay() {
        if (tv && external != null) external.onActivityDisplayChanged();
        if (!mac) return;
        int displayId = ExternalDisplay.activityDisplayId(this);
        ExternalDisplay.setLaunchDisplayId(displayId);
        int requested = android.content.pm.ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
        if (displayId == android.view.Display.DEFAULT_DISPLAY) {
            Boolean portrait = BootStats.macPanelPortrait(Kernel.cachedMacPanelSpec());
            requested = portrait == null ? getRequestedOrientation()
                    : portrait ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
                    : android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE;
        }
        if (getRequestedOrientation() != requested) setRequestedOrientation(requested);
        if (external != null) external.onActivityDisplayChanged();
    }

    private void rebuildMacControls() {
        boolean wasKeyboard = macControls.isKeyboardOpen();
        boolean wasBar = macControls.isBarOpen();
        macControls.setOnBarChange(null);
        if (wasBar) macControls.closeBar();
        macControls.releaseAllKeys();
        macRoot.removeView(macControls);
        macControls = newMacControls();
        macRoot.addView(macControls);
        if (wasKeyboard) macControls.setKeyboardOpen(true);
        else if (wasBar) macControls.setBarOpen(true);
        if (external != null) external.refreshState();
    }

    private final Runnable releaseKeysIfUnfocused = () -> {
        if (macControls == null) return;
        if (!hasWindowFocus() && (external == null || !external.hasWindowFocus())) {
            macControls.releaseAllKeys();
        }
    };

    private void scheduleKeyRelease() {
        View decor = getWindow().peekDecorView();
        if (decor != null) {
            decor.removeCallbacks(releaseKeysIfUnfocused);
            decor.post(releaseKeysIfUnfocused);
        } else {
            releaseKeysIfUnfocused.run();
        }
    }

    private final Runnable reapplyImmersive = () -> {
        if (!hasWindowFocus() || isFinishing() || isInMultiWindowMode()) return;
        if (Build.VERSION.SDK_INT >= 30 && !shouldRehideSystemBarsApi30()) return;
        applyImmersiveMode();
    };

    @Override
    protected void attachBaseContext(android.content.Context base) {
        appliedThemeMode = ThemePrefs.mode(base);
        super.attachBaseContext(AppLanguage.wrap(ThemePrefs.wrap(base)));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        pinAttemptedThisVisit = restorePinAttempted(savedInstanceState != null,
                savedInstanceState != null && savedInstanceState.getBoolean("pin_attempted"));
        unpinnedThisVisit = savedInstanceState != null && savedInstanceState.getBoolean("pin_unpinned");
        if (WatchActivity.companion && (!WatchActivity.available(this) || Setup.needed(this))) {
            finish();
            return;
        }
        visible = self;
        if (!Device.current(this).wifiBridge()) WifiLink.stop();
        if (Setup.needed(this)) {
            WifiLink.stop();
            startActivity(new android.content.Intent(this, SetupActivity.class));
            finish();
            return;
        }
        if (BootMenuActivity.show(this, savedInstanceState)) return;
        openedSize = savedInstanceState != null ? savedInstanceState.getParcelable("desktop_opened_size")
                : DesktopWindow.openedSize(this);
        openedDisplay = savedInstanceState != null ? savedInstanceState.getInt("desktop_opened_display", -1)
                : DesktopWindow.desktopDisplay(this);
        desktopArrived();
        if (!(this instanceof WatchActivity) && DesktopWindow.reshape(this, Device.current(this), savedInstanceState)) return;
        displayManager = getSystemService(DisplayManager.class);
        powerManager = getSystemService(android.os.PowerManager.class);
        BatteryLink.start(this);
        TorchLink.start(this);
        end = new Kernel.EndListener() {
            @Override
            public void onEnd(boolean restart) {
                if (!restart) {
                    runOnUiThread(MainActivity.this::finishAndRemoveTask);
                    return;
                }
                if (mac) ExternalDisplay.setLaunchDisplayId(ExternalDisplay.activityDisplayId(MainActivity.this));
                android.content.Context app = getApplicationContext();
                if (asksFirst() || Kernel.boot(app) != Kernel.State.RUNNING) BackgroundService.stop();
                runOnUiThread(() -> {
                    if (!isFinishing() && !isDestroyed()) {
                        recreatingAfterRestart = true;
                        recreate();
                    }
                });
            }

            @Override
            public boolean asksFirst() {
                return started && BootstrapAccounts.usesDefaultPassword(
                        new java.io.File(Kernel.home(getApplicationContext()), "root"));
            }

            @Override
            public void onFailure(boolean ran, boolean phantom, String why) {
                if (panel == null) return;
                displayedFailure = Kernel.displayFailure();
                String detail = phantom ? getString(R.string.status_failed_phantom)
                        : why != null ? why : getString(R.string.status_failed_detail);
                if (vision && !ran && displayedFailure != null)
                    detail = getString(R.string.vision_start_warning) + "\n" + detail;
                panel.showFailure(Device.current(MainActivity.this)
                        .words(getString(ran ? R.string.status_stopped : R.string.status_failed)).toString(), detail);
            }
        };
        Kernel.onEnd = end;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 28) configureDisplayCutout();
        if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);

        audio = getSystemService(android.media.AudioManager.class);
        maxVolume = Math.max(1, audio.getStreamMaxVolume(android.media.AudioManager.STREAM_MUSIC));
        sentVolume = getSharedPreferences("volume", MODE_PRIVATE).getFloat("sent", -1);
        Device device = Device.current(this);
        windowDevice = this instanceof WatchActivity ? null : device;
        tv = device == Device.TV;
        vision = device == Device.VISION;
        watch = device == Device.WATCH;
        mac = device == Device.MAC;
        phone = device.iphone();
        lastDensityDpi = getResources().getConfiguration().densityDpi;
        if (mac) {
            syncGuestDisplay();
        } else if (device == Device.HOMEVIEW) {
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_USER);
        } else if (tv || vision) {
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
        } else if (watch) {
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
        } else {
            android.view.WindowManager.LayoutParams attrs = getWindow().getAttributes();
            attrs.rotationAnimation = android.view.WindowManager.LayoutParams.ROTATION_ANIMATION_JUMPCUT;
            getWindow().setAttributes(attrs);
            orientationLock = new OrientationLockSync(this, device, this::syncRequestedOrientation,
                    () -> panel != null && panel.orientationSettled(),
                    () -> { if (panel != null) panel.resyncOrientation(); });
        }
        panel = new PanelView(this);
        if (phone) getSharedPreferences("panel", MODE_PRIVATE)
                .registerOnSharedPreferenceChangeListener(lockPrefChanged);
        if (orientationLock != null) {
            panel.onOrientationResynced(orientationLock::onOrientationSettled);
            applyRequestedOrientation(orientationLock.initialRequestedOrientation());
        }
        newLink();
        if (device.ios()) LocationLink.ask(this);
        else if (device == Device.MAC) LocationLink.askWifi(this);
        if (device.ios()) {
            homeReady = new HomeReady(this, panel, new GuestShare(this, device.home(this)), () -> {
                Gpu.fastBooted(MainActivity.this);
                if (orientationLock != null) orientationLock.onHomeReady();
                int boot = Kernel.generation();
                runOnUiThread(() -> {
                    bluetooth.reconcile();
                    if (device.iphone()) {
                        watchReadyBoot = boot;
                        floatWatchIfReady();
                    }
                });
            });
        }
        android.widget.FrameLayout root = new android.widget.FrameLayout(this);
        performance = new PerformanceOverlay(this, panel);
        android.view.View content;
        if (watch) content = withWatchCase(panel);
        else if (mac) {
            content = withMacControls(panel);
            macControls.reloadPrefs();
            macControls.updateHardwareKeyboard(getResources().getConfiguration());
            panel.setFocusableInTouchMode(true);
            panel.setDefaultFocusHighlightEnabled(false);
            panel.requestFocus();
        } else {
            getWindow().addFlags(WindowManager.LayoutParams.FLAG_ALT_FOCUSABLE_IM);
            if (device == Device.PAD || device == Device.HOMEVIEW) content = panel.withZoomButton();
            else content = Build.VERSION.SDK_INT >= 30 ? aboveNavigationBar(panel) : panel;
            if (tv) content = withTvControls(panel, content);
        }
        root.addView(content, new android.widget.FrameLayout.LayoutParams(
                android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
                android.widget.FrameLayout.LayoutParams.MATCH_PARENT));
        if (vision) addVisionControls(root);
        if (!(this instanceof WatchActivity)) {
            android.widget.FrameLayout.LayoutParams overlayParams = new android.widget.FrameLayout.LayoutParams(
                    android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                    android.widget.FrameLayout.LayoutParams.WRAP_CONTENT);
            overlayParams.gravity = android.view.Gravity.TOP | android.view.Gravity.CENTER_HORIZONTAL;
            root.addView(performance, overlayParams);
        }
        setContentView(root);
        if (device.iphone() && hasPip(this)) panel.onLayout(this::updatePip);
        if (Build.VERSION.SDK_INT >= 30) installImmersiveInsetsListener();
        applyImmersiveMode();
        if (!tv && Build.VERSION.SDK_INT >= 34) followBackGestures();
        else if (Build.VERSION.SDK_INT >= 33) takeBack();
        if (!watch && !vision) Installer.recover(this);
        if (savedInstanceState == null) Installer.handle(this, getIntent());
        if (device.iphone()) {
            quickActions = new GuestQuickActions(this, panel);
            bootHelp = new BootHelp(this);
        }
        if (savedInstanceState == null) handleQuickActions(getIntent());
        else pendingQuickActions = savedInstanceState.getBoolean("pending_quick_actions", false);
        UpdateCheck.onLaunch(this);
        if (savedInstanceState == null) maybeWarnBatteryOptimization();
    }

    private Dialogs.Modal batteryDialog;

    private void maybeWarnBatteryOptimization() {
        if (isFinishing() || isDestroyed() || isInPictureInPictureMode()) return;
        if (!Setup.shouldPromptBatteryOnLaunch(this)) return;
        if (batteryDialog != null) batteryDialog.dismiss();
        batteryDialog = Dialogs.builder(this)
                .setTitle(R.string.battery_warn_title)
                .setMessage(Device.current(this).words(getString(R.string.battery_warn_body)))
                .setPositiveButton(R.string.battery_allow, (d, w) -> Setup.requestBatteryUnrestricted(this))
                .setNegativeButton(R.string.battery_dont_ask, (d, w) -> Setup.dismissBatteryPrompt(this))
                .show();
    }

    @Override
    protected void onNewIntent(android.content.Intent intent) {
        super.onNewIntent(intent);
        if (ACTION_MAC_RESTARTED.equals(intent.getAction())) {
            if (!isFinishing() && !isDestroyed()) recreate();
            return;
        }
        if (hasWindowFocus()) GuestClipboard.onPanelFocus(this);
        Installer.handle(this, intent);
        handleQuickActions(intent);
    }

    private void handleQuickActions(android.content.Intent intent) {
        if (quickActions == null || !GuestQuickActions.ACTION.equals(intent.getAction())) return;
        if (hasWindowFocus()) quickActions.show();
        else pendingQuickActions = true;
    }

    private boolean pendingQuickActions;
    private boolean recreatePendingQuickActions;

    private void addVisionControls(android.widget.FrameLayout root) {
        float density = getResources().getDisplayMetrics().density;
        int size = Math.round(44 * density), gap = Math.round(6 * density);
        android.widget.LinearLayout buttons = new android.widget.LinearLayout(this);
        buttons.setOrientation(android.widget.LinearLayout.VERTICAL);
        int[] labels = {R.string.vision_home, R.string.vision_zoom, R.string.vision_rotate, R.string.vision_keys};
        String[] icons = {"\u2302", "\u2295", "\u21bb", "\u2328\ufe0e"};
        for (int i = 0; i < labels.length; i++) {
            android.widget.TextView button = new android.widget.TextView(this);
            button.setText(icons[i]);
            button.setContentDescription(getString(labels[i]));
            button.setGravity(android.view.Gravity.CENTER);
            button.setTextColor(Floating.INK);
            button.setTextSize(android.util.TypedValue.COMPLEX_UNIT_DIP, i == 1 ? 18 : 24);
            button.setBackground(Floating.button(this, 22));
            if (i == 0) button.setOnClickListener(v -> {
                visionKeyboard.close();
                panel.home();
            });
            else if (i == 1) button.setOnClickListener(v -> {
                visionKeyboard.close();
                panel.toggleVisionZoom();
            });
            else if (i == 2) button.setOnClickListener(v -> {
                visionKeyboard.close();
                panel.cancelTouches();
                boolean wide = panel.getWidth() >= panel.getHeight();
                setRequestedOrientation(wide ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_PORTRAIT
                        : android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE);
            });
            else {
                visionKeyboard = new VisionKeyboard(this, button);
                android.widget.FrameLayout.LayoutParams keys = new android.widget.FrameLayout.LayoutParams(
                        android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
                        android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                        android.view.Gravity.BOTTOM | android.view.Gravity.CENTER_HORIZONTAL);
                keys.bottomMargin = gap * 2;
                root.addView(visionKeyboard, keys);
                button.setOnClickListener(v -> {
                    if (visionKeyboard.close() || !panel.showsIos()) return;
                    panel.cancelTouches();
                    if (!visionKeyboard.open(link.keyboard))
                        android.widget.Toast.makeText(this, R.string.vision_keys_busy,
                                android.widget.Toast.LENGTH_SHORT).show();
                });
            }
            android.widget.LinearLayout.LayoutParams row = new android.widget.LinearLayout.LayoutParams(size, size);
            if (i > 0) row.topMargin = gap;
            buttons.addView(button, row);
        }
        android.widget.FrameLayout.LayoutParams params = new android.widget.FrameLayout.LayoutParams(
                size, android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.END | android.view.Gravity.CENTER_VERTICAL);
        params.setMarginEnd(gap);
        root.addView(buttons, params);

        android.widget.TextView hint = new android.widget.TextView(this);
        hint.setText(R.string.vision_home_hint);
        hint.setTextColor(0xffdae3f1);
        hint.setTextSize(13);
        hint.setGravity(android.view.Gravity.CENTER);
        hint.setPadding(gap * 3, gap, gap * 3, gap);
        hint.setVisibility(View.GONE);
        android.widget.FrameLayout.LayoutParams top = new android.widget.FrameLayout.LayoutParams(
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                android.view.Gravity.TOP | android.view.Gravity.CENTER_HORIZONTAL);
        top.topMargin = 5 * gap;
        root.addView(hint, top);
        panel.visionHint(hint);
    }

    private void backWithoutGesture() {
        if (visionKeyboard != null && visionKeyboard.close()) return;
        if (macControls != null && macControls.isBarOpen()) {
            macControls.closeBar();
            return;
        }
        if (mac || !panel.showsIos()) {
            moveTaskToBack(true);
        } else {
            panel.home();
        }
    }

    private boolean touchTaken;

    private void backUnseen() {
        if (vision) {
            backWithoutGesture();
            return;
        }
        if (tv && panel.showsIos()) {
            panel.tvPress(TvRemote.BACK);
            return;
        }
        if (mac || !panel.showsIos()) {
            boolean swiped = touchTaken;
            touchTaken = false;
            if (swiped || macControls == null || !macControls.commandDelete()) backWithoutGesture();
            return;
        }
        int edge = panel.takenEdge();
        if (edge == PanelView.EDGE_RIGHT) {
            if (rightEdgeForwardsToIos(this)) {
                if (panel.backStart(panel.getWidth(), panel.getHeight() / 2f, true)) panel.backEnd(true);
            } else {
                backWithoutGesture();
            }
            return;
        }
        if (edge == PanelView.EDGE_NONE && hasBackButton()) backWithoutGesture();
    }

    private boolean hasBackButton() {
        if (Build.VERSION.SDK_INT < 29) return true;
        int id = getResources().getIdentifier("config_navBarInteractionMode", "integer", "android");
        return id != 0 && getResources().getInteger(id) != 2;
    }

    @android.annotation.TargetApi(34)
    private float[] inPanel(BackEvent e) {
        int[] at = new int[2];
        panel.getLocationInWindow(at);
        return new float[] {e.getTouchX() - at[0], e.getTouchY() - at[1]};
    }

    @android.annotation.TargetApi(34)
    private void followBackGestures() {
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                new OnBackAnimationCallback() {
                    private boolean following;
                    private boolean fromEdge;
                    private boolean swiped;
                    private boolean homeGesture;

                    @Override
                    public void onBackStarted(BackEvent e) {
                        int swipeEdge = e.getSwipeEdge();
                        boolean left = swipeEdge == BackEvent.EDGE_LEFT;
                        boolean right = swipeEdge == BackEvent.EDGE_RIGHT;
                        swiped = (left || right) && (e.getTouchX() > 0f || e.getTouchY() > 0f);
                        boolean rightForIos = right && rightEdgeForwardsToIos(MainActivity.this);
                        boolean rightForHome = right && !rightForIos && Device.current(MainActivity.this).ios();
                        fromEdge = !mac && !vision && (left || rightForIos || rightForHome);
                        homeGesture = !mac && rightForHome;
                        float[] at = inPanel(e);
                        if (homeGesture) {
                            boolean hasTouch = e.getTouchX() != 0f || e.getTouchY() != 0f;
                            following = panel.homeStart(hasTouch ? at[0] : Float.NaN, e.getProgress());
                        } else {
                            following = fromEdge && panel.backStart(at[0], at[1], rightForIos);
                        }
                    }

                    @Override
                    public void onBackProgressed(BackEvent e) {
                        if (!following) return;
                        float[] at = inPanel(e);
                        if (homeGesture) {
                            boolean hasTouch = e.getTouchX() != 0f || e.getTouchY() != 0f;
                            panel.homeMove(hasTouch ? at[0] : Float.NaN, e.getProgress());
                        } else {
                            panel.backMove(at[0], at[1]);
                        }
                    }

                    @Override
                    public void onBackCancelled() {
                        if (following) panel.backEnd(false);
                        following = fromEdge = homeGesture = swiped = false;
                    }

                    @Override
                    public void onBackInvoked() {
                        boolean wasFollowing = following, wasFromEdge = fromEdge, wasSwiped = swiped;
                        following = fromEdge = homeGesture = swiped = false;
                        if (wasFollowing) panel.backEnd(true);
                        else if (!wasSwiped && macControls != null && macControls.commandDelete()) return;
                        else if (!wasFromEdge || !panel.showsIos()) backWithoutGesture();
                    }
                });
    }

    @android.annotation.TargetApi(33)
    private void takeBack() {
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                this::backUnseen);
    }

    static final class ReturnKey {
        private int pressed = KeyEvent.KEYCODE_UNKNOWN;

        void cancel() { pressed = KeyEvent.KEYCODE_UNKNOWN; }

        boolean handle(KeyEvent e, PanelLink link) {
            if (e.getAction() == KeyEvent.ACTION_DOWN) {
                if (e.getRepeatCount() == 0) pressed = e.getKeyCode();
                return true;
            }
            if (e.getAction() != KeyEvent.ACTION_UP || pressed != e.getKeyCode()) return false;
            cancel();
            if (!e.isCanceled()) link.tapReturn();
            return true;
        }
    }

    @Override
    public boolean dispatchKeyShortcutEvent(KeyEvent e) {
        if (!watch && !mac && link != null && (gamepad.key(e) || panel.mouseKey(e) || link.keyboard.key(e))) return true;
        return super.dispatchKeyShortcutEvent(e);
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (e.getAction() == KeyEvent.ACTION_DOWN && e.getRepeatCount() == 0
                && (e.getKeyCode() != KeyEvent.KEYCODE_BACK || e.getScanCode() != 0)) touchTaken = false;
        if (tv) {
            int code = e.getKeyCode();
            if (code == KeyEvent.KEYCODE_VOLUME_UP
                    || code == KeyEvent.KEYCODE_VOLUME_DOWN
                    || code == KeyEvent.KEYCODE_VOLUME_MUTE) {
                return super.dispatchKeyEvent(e);
            }
        }
        if (tv && panel != null && panel.tvPhysicalKey(e)) return true;
        if (mac && e.getKeyCode() == KeyEvent.KEYCODE_BACK
                && (e.isFromSource(InputDevice.SOURCE_MOUSE) || e.isFromSource(InputDevice.SOURCE_TOUCHPAD))) {
            return true;
        }
        if (!watch && !mac && panel != null && panel.stylusButtonKey(e)) return true;
        if (!watch && !mac && link != null && (gamepad.key(e) || panel.mouseKey(e) || link.keyboard.key(e))) return true;
        if (e.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (e.getAction() == KeyEvent.ACTION_UP) {
                if (e.isCanceled()) touchTaken = false;
                else backUnseen();
            }
            return true;
        }
        if (macControls != null && macControls.handleKeyEvent(e)) return true;
        int usage;
        switch (e.getKeyCode()) {
            case KeyEvent.KEYCODE_ENTER:
            case KeyEvent.KEYCODE_NUMPAD_ENTER:
                View focused = getCurrentFocus();
                if (watch || mac || panel == null || !hasWindowFocus() || !panel.showsIos()
                        || (focused != null && focused != panel)) {
                    returnKey.cancel();
                    return super.dispatchKeyEvent(e);
                }
                return returnKey.handle(e, link) || super.dispatchKeyEvent(e);
            case KeyEvent.KEYCODE_VOLUME_UP:
            case KeyEvent.KEYCODE_VOLUME_DOWN:
                if (watch) { usage = 0; break; }
                if (e.getRepeatCount() == 0 && (e.getAction() == KeyEvent.ACTION_DOWN || e.getAction() == KeyEvent.ACTION_UP))
                    volumeKeys.handle(e.getKeyCode() == KeyEvent.KEYCODE_VOLUME_UP,
                            e.getAction() == KeyEvent.ACTION_DOWN, e.isCanceled(), !mac);
                return true;
            case KeyEvent.KEYCODE_HEADSETHOOK:
            case KeyEvent.KEYCODE_MEDIA_PLAY_PAUSE: usage = PanelLink.USAGE_PLAY_PAUSE; break;
            case KeyEvent.KEYCODE_MEDIA_PLAY: usage = PanelLink.USAGE_PLAY; break;
            case KeyEvent.KEYCODE_MEDIA_PAUSE: usage = PanelLink.USAGE_PAUSE; break;
            case KeyEvent.KEYCODE_MEDIA_NEXT: usage = PanelLink.USAGE_NEXT; break;
            case KeyEvent.KEYCODE_MEDIA_PREVIOUS: usage = PanelLink.USAGE_PREVIOUS; break;
            case KeyEvent.KEYCODE_VOLUME_MUTE: usage = PanelLink.USAGE_MUTE; break;
            default: return super.dispatchKeyEvent(e);
        }
        if (watch && usage == 0) {
            if (e.getAction() == KeyEvent.ACTION_DOWN && watchCase != null)
                watchCase.spin(e.getKeyCode() == KeyEvent.KEYCODE_VOLUME_UP, e.getRepeatCount());
            return true;
        }
        if (e.getRepeatCount() == 0 && (e.getAction() == KeyEvent.ACTION_DOWN || e.getAction() == KeyEvent.ACTION_UP))
            link.key(usage, e.getAction() == KeyEvent.ACTION_DOWN);
        return true;
    }

    @Override
    public boolean dispatchTouchEvent(android.view.MotionEvent e) {
        if (e.getActionMasked() == android.view.MotionEvent.ACTION_DOWN) touchTaken = false;
        else if (e.getActionMasked() == android.view.MotionEvent.ACTION_CANCEL) touchTaken = true;
        if (!watch && !mac && e.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD) && gamepad.touch(e)) return true;
        boolean wakeAfter = macControls != null && macControls.onPhoneTouchBeforeDispatch(e);
        boolean handled = super.dispatchTouchEvent(e);
        if (wakeAfter) macControls.wakeFromBlackout();
        return handled;
    }

    @Override
    public boolean dispatchGenericMotionEvent(android.view.MotionEvent e) {
        if (!watch && !mac && ((e.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD) && gamepad.touch(e))
                || gamepad.motion(e))) return true;
        return super.dispatchGenericMotionEvent(e);
    }

    private final android.hardware.input.InputManager.InputDeviceListener inputDevices =
            new android.hardware.input.InputManager.InputDeviceListener() {
                @Override public void onInputDeviceAdded(int id) { inputDevicesChanged(); }
                @Override public void onInputDeviceRemoved(int id) {
                    if (macControls != null) macControls.inputDeviceRemoved(id);
                    if (mac && panel != null) panel.cancelExternalTouches();
                    if (tv && panel != null) panel.tvInputDeviceRemoved(id);
                    inputDevicesChanged();
                }
                @Override public void onInputDeviceChanged(int id) { inputDevicesChanged(); }
            };

    private void inputDevicesChanged() {
        if (mac) return;
        panel.mouseDevicesChanged();
        link.keyboard.devicesChanged();
        gamepad.devicesChanged();
        sound.devicesChanged(this);
    }

    private void syncKeyCapture() {
        if (keyCapture != null)
            keyCapture.focus(resumed && panelHasFocus() && !isInPictureInPictureMode());
    }

    private void inputFocus(boolean focused) {
        syncKeyCapture();
        if (watch || mac || link == null) return;
        if (tv && panel != null) panel.tvInputFocus(focused);
        link.keyboard.focus(focused);
        panel.mouseFocus(focused);
        gamepad.focus(focused);
    }

    @android.annotation.TargetApi(28)
    private void configureDisplayCutout() {
        WindowManager.LayoutParams attrs = getWindow().getAttributes();
        attrs.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
                ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(attrs);
    }

    static final String NAV_BAR = "navigation-bar";
    static final String STATUS_ROOM = "status-bar-room";
    static final String BOTTOM_ROOM = "bottom-gesture-room";
    static final String RIGHT_EDGE_HOME = "right-edge-home";
    static final String PIN_SCREEN = "pin-screen";
    private boolean pinAttemptedThisVisit;
    private boolean unpinnedThisVisit;

    static boolean rightEdgeForwardsToIos(android.content.Context c) {
        return Device.current(c).iphone()
                && !c.getSharedPreferences("panel", MODE_PRIVATE).getBoolean(RIGHT_EDGE_HOME, true);
    }

    static boolean restorePinAttempted(boolean saved, boolean attempted) {
        return saved && attempted;
    }

    private boolean wantsScreenPin() {
        return Device.current(this).iphone()
                && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(PIN_SCREEN, false);
    }

    private void maybePinScreen() {
        if (!resumed || !hasWindowFocus() || pinAttemptedThisVisit || isFinishing()
                || isInPictureInPictureMode() || !wantsScreenPin()) return;
        if (isScreenPinned()) {
            pinAttemptedThisVisit = true;
            return;
        }
        try {
            startLockTask();
            pinAttemptedThisVisit = true;
        } catch (IllegalArgumentException | IllegalStateException | SecurityException e) {
            android.util.Log.w("iDroid", "auto startLockTask unavailable", e);
        }
    }

    boolean isScreenPinned() {
        android.app.ActivityManager am = getSystemService(android.app.ActivityManager.class);
        return am != null && am.getLockTaskModeState() != android.app.ActivityManager.LOCK_TASK_MODE_NONE;
    }

    void unpinIfPinned() {
        if (!isScreenPinned()) return;
        try {
            stopLockTask();
        } catch (IllegalStateException | SecurityException e) {
            android.util.Log.w("iDroid", "stopLockTask failed", e);
        }
    }

    void toggleScreenPin() {
        if (isScreenPinned()) {
            unpinIfPinned();
            unpinnedThisVisit = true;
            return;
        }
        try {
            startLockTask();
            pinAttemptedThisVisit = true;
            unpinnedThisVisit = false;
        } catch (IllegalArgumentException | IllegalStateException | SecurityException e) {
            android.util.Log.w("iDroid", "startLockTask unavailable", e);
            android.widget.Toast.makeText(this, R.string.nav_pin_unavailable,
                    android.widget.Toast.LENGTH_LONG).show();
        }
    }

    private boolean leavesRoomAtTop() {
        return Build.VERSION.SDK_INT >= 30 && Device.current(this).iphone()
                && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(STATUS_ROOM, false);
    }

    private boolean leavesRoomAtBottom() {
        return Build.VERSION.SDK_INT >= 30 && Device.current(this).iphone()
                && !keepsNavigationBar()
                && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(BOTTOM_ROOM, false);
    }

    private boolean keepsNavigationBar() {
        return Build.VERSION.SDK_INT >= 30 && Device.current(this).iphone()
                && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(NAV_BAR, false);
    }

    @android.annotation.TargetApi(30)
    private View aboveNavigationBar(PanelView panel) {
        android.widget.FrameLayout root = new android.widget.FrameLayout(this);
        root.setBackgroundColor(0xff000000);
        root.addView(panel);
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            float density = getResources().getDisplayMetrics().density;
            android.graphics.Insets nav = keepsNavigationBar()
                    ? insets.getInsets(WindowInsets.Type.navigationBars()) : android.graphics.Insets.NONE;
            int top = 0;
            if (leavesRoomAtTop()) {
                top = EdgeRoom.top(insets.getInsetsIgnoringVisibility(WindowInsets.Type.statusBars()).top,
                        Math.round(4 * density));
            }
            int bottom = nav.bottom;
            if (bottom == 0 && leavesRoomAtBottom()) {
                bottom = EdgeRoom.bottom(
                        insets.getInsetsIgnoringVisibility(WindowInsets.Type.mandatorySystemGestures()).bottom,
                        insets.getInsetsIgnoringVisibility(WindowInsets.Type.systemGestures()).bottom,
                        Math.round(16 * density));
            }
            panel.setAboveNavigationBar(nav.bottom > 0);
            v.setPadding(nav.left, top, nav.right, bottom);
            return insets;
        });
        return root;
    }

    @android.annotation.TargetApi(30)
    private int hiddenBars() {
        return keepsNavigationBar() ? WindowInsets.Type.statusBars() : WindowInsets.Type.systemBars();
    }

    @android.annotation.TargetApi(30)
    private void installImmersiveInsetsListener() {
        View decor = getWindow().getDecorView();
        decor.setOnApplyWindowInsetsListener((v, insets) -> {
            if (hasWindowFocus() && !isInMultiWindowMode()
                    && (insets.isVisible(WindowInsets.Type.statusBars())
                        || (!keepsNavigationBar() && insets.isVisible(WindowInsets.Type.navigationBars())))
                    && !insets.isVisible(WindowInsets.Type.ime())) {
                v.removeCallbacks(reapplyImmersive);
                v.postDelayed(reapplyImmersive, IMMERSIVE_REHIDE_DELAY_MS);
            } else {
                v.removeCallbacks(reapplyImmersive);
            }
            return v.onApplyWindowInsets(insets);
        });
    }

    @android.annotation.TargetApi(30)
    private boolean shouldRehideSystemBarsApi30() {
        View decor = getWindow().peekDecorView();
        WindowInsets insets = decor != null ? decor.getRootWindowInsets() : null;
        if (insets == null) return true;
        if (insets.isVisible(WindowInsets.Type.ime())) return false;
        return insets.isVisible(WindowInsets.Type.statusBars())
                || (!keepsNavigationBar() && insets.isVisible(WindowInsets.Type.navigationBars()));
    }

    private void applyImmersiveMode() {
        if (isFinishing() || isInPictureInPictureMode()) return;
        setImmersive(true);
        View decor = getWindow().peekDecorView();
        if (decor != null) decor.removeCallbacks(reapplyImmersive);
        if (Build.VERSION.SDK_INT >= 30) applyImmersiveApi30();
        else applyImmersiveLegacy();
    }

    @android.annotation.TargetApi(30)
    private void applyImmersiveApi30() {
        WindowInsetsController c = getWindow().getInsetsController();
        if (c == null) return;
        c.setSystemBarsBehavior(WindowInsetsController.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE);
        int hide = hiddenBars();
        c.hide(hide);
        if (hide != WindowInsets.Type.systemBars()) c.show(WindowInsets.Type.navigationBars());
        boolean room = leavesRoomAtTop();
        boolean bottomRoom = leavesRoomAtBottom();
        if (hide != shownBarsApplied || room != topRoomApplied || bottomRoom != bottomRoomApplied) {
            shownBarsApplied = hide;
            topRoomApplied = room;
            bottomRoomApplied = bottomRoom;
            View decor = getWindow().peekDecorView();
            if (decor != null) decor.requestApplyInsets();
        }
    }

    private int shownBarsApplied;
    private boolean topRoomApplied;
    private boolean bottomRoomApplied;

    @SuppressWarnings("deprecation")
    private void applyImmersiveLegacy() {
        getWindow().getDecorView().setSystemUiVisibility(
                View.SYSTEM_UI_FLAG_IMMERSIVE_STICKY
                | View.SYSTEM_UI_FLAG_FULLSCREEN
                | View.SYSTEM_UI_FLAG_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_STABLE
                | View.SYSTEM_UI_FLAG_LAYOUT_HIDE_NAVIGATION
                | View.SYSTEM_UI_FLAG_LAYOUT_FULLSCREEN);
    }

    static final String PIP = "picture-in-picture";
    static final String AUDIO_EFFECTS = "audio-effects";
    private boolean resumed;
    private boolean phone;
    private boolean lockEntryPending = true;
    private volatile boolean started;
    private boolean lockReceiverRegistered;
    private final android.content.BroadcastReceiver lockReceiver =
            new android.content.BroadcastReceiver() {
                @Override
                public void onReceive(android.content.Context context, android.content.Intent intent) {
                    if (android.content.Intent.ACTION_SCREEN_OFF.equals(intent.getAction())) {
                        lockEntryPending = true;
                        if (panel != null && lockScreen() && !isInPictureInPictureMode())
                            panel.lockGuest();
                    } else if (android.content.Intent.ACTION_USER_PRESENT.equals(intent.getAction())) {
                        if (resumed && !isInPictureInPictureMode()) {
                            lockEntryPending = false;
                            if (lockScreen() && panel != null) panel.wakeGuest();
                        } else if (!isInPictureInPictureMode()) lockEntryPending = true;
                    }
                }
            };
    private final android.content.SharedPreferences.OnSharedPreferenceChangeListener
            lockPrefChanged = (prefs, key) -> {
                if (!LockScreen.LOCK_PREF.equals(key)) return;
                if (prefs.getBoolean(LockScreen.LOCK_PREF, false)) registerLockReceiver();
                else {
                    unregisterLockReceiver();
                    if (panel != null) panel.cancelGuestLock();
                }
            };

    private boolean lockScreen() {
        return phone && getSharedPreferences("panel", MODE_PRIVATE)
                .getBoolean(LockScreen.LOCK_PREF, false);
    }

    private void registerLockReceiver() {
        if (!phone || !started || lockReceiverRegistered) return;
        if (!lockScreen()) return;
        android.content.IntentFilter lock = new android.content.IntentFilter();
        lock.addAction(android.content.Intent.ACTION_SCREEN_OFF);
        lock.addAction(android.content.Intent.ACTION_USER_PRESENT);
        if (Build.VERSION.SDK_INT >= 33)
            registerReceiver(lockReceiver, lock, android.content.Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(lockReceiver, lock);
        lockReceiverRegistered = true;
    }

    private void unregisterLockReceiver() {
        if (!lockReceiverRegistered) return;
        unregisterReceiver(lockReceiver);
        lockReceiverRegistered = false;
    }

    private int watchReadyBoot = -1;

    boolean bootAbandoned() {
        return false;
    }

    private void floatWatchIfReady() {
        if (watchReadyBoot < 0 || !resumed || !hasWindowFocus() || isFinishing() || isDestroyed()
                || isInPictureInPictureMode() || !Kernel.takeWatchLaunch(watchReadyBoot)) return;
        if (!getSharedPreferences("panel", MODE_PRIVATE).getBoolean(WatchActivity.AUTO_FLOAT, false)
                || !pipAllowed(this) || wantsScreenPin() || isScreenPinned()
                || !WatchActivity.available(this) || Kernel.companionRunning(this)) return;
        try {
            startActivity(new android.content.Intent(this, WatchActivity.class)
                    .addFlags(android.content.Intent.FLAG_ACTIVITY_NO_USER_ACTION)
                    .putExtra(WatchActivity.AUTO_FLOAT, true));
        } catch (android.content.ActivityNotFoundException | SecurityException e) {
            android.util.Log.w("iDroid", "Cannot open companion watch", e);
        }
    }

    static boolean hasPip(android.content.Context c) {
        return c.getPackageManager().hasSystemFeature(android.content.pm.PackageManager.FEATURE_PICTURE_IN_PICTURE);
    }

    static boolean pipAllowed(android.content.Context c) {
        if (!hasPip(c)) return false;
        android.app.AppOpsManager ops = c.getSystemService(android.app.AppOpsManager.class);
        if (ops == null) return true;
        int uid = android.os.Process.myUid();
        String op = android.app.AppOpsManager.OPSTR_PICTURE_IN_PICTURE;
        try {
            int mode = Build.VERSION.SDK_INT >= 29 ? ops.unsafeCheckOpNoThrow(op, uid, c.getPackageName())
                    : ops.checkOpNoThrow(op, uid, c.getPackageName());
            return mode != android.app.AppOpsManager.MODE_IGNORED && mode != android.app.AppOpsManager.MODE_ERRORED;
        } catch (RuntimeException e) {
            return true;
        }
    }

    private boolean wantsPip() {
        return Device.current(this).iphone() && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(PIP, false);
    }

    private android.app.PictureInPictureParams pipParams() {
        android.app.PictureInPictureParams.Builder b = new android.app.PictureInPictureParams.Builder();
        android.graphics.RectF bounds = new android.graphics.RectF();
        panel.screen(bounds);
        if (!bounds.isEmpty()) {
            int[] xy = new int[2];
            if (Build.VERSION.SDK_INT >= 33) panel.getLocationInWindow(xy);
            else panel.getLocationOnScreen(xy);
            bounds.offset(xy[0], xy[1]);
            android.graphics.Rect source = new android.graphics.Rect();
            bounds.round(source);
            int ratio = Math.round(10000f * bounds.width() / bounds.height());
            b.setAspectRatio(new android.util.Rational(Math.max(4200, Math.min(23800, ratio)), 10000));
            if (!source.isEmpty()) b.setSourceRectHint(source);
        }
        if (Build.VERSION.SDK_INT >= 31) b.setAutoEnterEnabled(wantsPip());
        return b.build();
    }

    private void updatePip() {
        if (Build.VERSION.SDK_INT < 31 || !resumed || panel == null || watch || !hasPip(this)
                || isFinishing() || isDestroyed() || isInPictureInPictureMode()) return;
        try { setPictureInPictureParams(pipParams()); }
        catch (IllegalStateException | IllegalArgumentException e) { android.util.Log.w("iDroid", "PiP unavailable", e); }
    }

    @android.annotation.TargetApi(29)
    @Override
    public void onTopResumedActivityChanged(boolean topResumed) {
        super.onTopResumedActivityChanged(topResumed);
        if (topResumed) updatePip();
    }

    @Override
    protected void onUserLeaveHint() {
        super.onUserLeaveHint();
        pinAttemptedThisVisit = false;
        unpinnedThisVisit = false;
        if (Build.VERSION.SDK_INT >= 31 || panel == null || watch || isFinishing()
                || isInPictureInPictureMode() || !hasPip(this) || !wantsPip()) return;
        try { enterPictureInPictureMode(pipParams()); }
        catch (IllegalStateException | IllegalArgumentException e) { android.util.Log.w("iDroid", "PiP unavailable", e); }
    }

    private void openCameraLink() {
        if (camera != null) { camera.resume(); return; }
        try { camera = new CameraLink(this); }
        catch (java.io.IOException e) { android.util.Log.w("iDroidCamera", "Cannot serve camera", e); }
    }

    private void syncRequestedOrientation() {
        if (android.os.Looper.myLooper() != android.os.Looper.getMainLooper()) {
            runOnUiThread(this::syncRequestedOrientation);
            return;
        }
        if (orientationLock != null) applyRequestedOrientation(orientationLock.currentRequestedOrientation());
    }

    private void applyRequestedOrientation(int orientation) {
        if (watch || mac || isFinishing() || isDestroyed() || isInPictureInPictureMode()) return;
        if (orientation != appliedOrientation) {
            appliedOrientation = orientation;
            panel.setPortraitLocked(orientation == android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
            int previous = getRequestedOrientation();
            setRequestedOrientation(orientation);
            android.view.Display display = currentDisplay();
            android.util.Log.i("iDroid", "orientation window requested=" + orientation
                    + " previous=" + previous
                    + " config=" + getResources().getConfiguration().orientation
                    + " displayRotation=" + (display != null ? display.getRotation() : -1));
        }
    }

    private void syncPerformanceOverlay(boolean inPip) {
        if (performance == null) return;
        boolean hidden = !resumed || inPip
                || (macControls != null && (macControls.isBarOpen() || macControls.isBlackedOut()));
        performance.sync(hidden);
    }
    private void syncMic(boolean focused) {
        if (!guestBooted) return;
        if (MicLink.available(this)) {
            if (mic == null) mic = new MicLink(this);
            mic.focus(focused);
        } else if (mic != null) {
            mic.focus(false);
            mic = null;
        }
    }

    @Override
    public void onMultiWindowModeChanged(boolean multi, Configuration config) {
        super.onMultiWindowModeChanged(multi, config);
        desktopArrived();
        if (panel != null) panel.windowModeChanged();
    }

    @Override
    public void onPictureInPictureModeChanged(boolean small, android.content.res.Configuration config) {
        super.onPictureInPictureModeChanged(small, config);
        syncMic(!small && resumed && hasWindowFocus());
        bluetooth.focus(resumed && hasWindowFocus() && !small);
        if (panel == null) return;
        if (quickActions != null) quickActions.setActive(resumed && !small);
        if (small) {
            inputFocus(false);
            if (bootHelp != null) bootHelp.hide();
            syncPerformanceOverlay(true);
            lockEntryPending = false;
            panel.cancelTouches();
            if (camera != null) camera.pause();
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            if (panel.isPanelOn()) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            if (orientationLock != null) applyRequestedOrientation(orientationLock.currentRequestedOrientation());
            if (resumed) {
                if (!watch) {
                    inputFocus(panelHasFocus());
                    openCameraLink();
                }
                applyImmersiveMode();
                updatePip();
                syncPerformanceOverlay(false);
            }
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        desktopArrived();
        if (link != null) link.refreshDisplayRotation();
        if (motionLink != null) motionLink.refreshDisplay(this);
        syncGuestDisplay();
        if (panel != null) panel.windowModeChanged();
        if (newConfig.densityDpi != lastDensityDpi) {
            lastDensityDpi = newConfig.densityDpi;
            if (panel != null) panel.onDensityChanged();
            if (watchCase != null) watchCase.onDensityChanged();
            if (mac && macRoot != null && macControls != null) rebuildMacControls();
        }
        if (mac && macControls != null) macControls.updateHardwareKeyboard(newConfig);
        if (panel != null && !mac && !watch) panel.syncRotation();
    }

    private void applyPanelBrightness() {
        if (macControls != null && macControls.isBlackedOut()) {
            WindowBrightness.setBlackout(this, true);
            return;
        }
        if (tvControls != null && tvControls.isDark()) {
            WindowBrightness.setBlackout(this, true);
            return;
        }
        if (panel != null) panel.applyBrightness(this);
        else WindowBrightness.apply(this);
    }

    static void refreshBrightnessFromPrefs() {
        MainActivity a = visible == null ? null : visible.get();
        if (a == null || a.isFinishing() || a.isDestroyed()) return;
        a.runOnUiThread(a::applyPanelBrightness);
    }

    @Override
    public void onUserInteraction() {
        super.onUserInteraction();
        bluetooth.input();
    }

    private void requestMetaKeys() {
        try {
            Class<?> c = Class.forName("com.samsung.android.view.SemWindowManager");
            Object wm = c.getMethod("getInstance").invoke(null);
            c.getMethod("requestMetaKeyEvent", android.content.ComponentName.class, boolean.class)
                    .invoke(wm, getComponentName(), true);
        } catch (ReflectiveOperationException | RuntimeException | LinkageError e) {
        }
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!isFinishing() && (AppLanguage.needsRefresh(this)
                || appliedThemeMode != ThemePrefs.mode(this))) {
            if (pendingQuickActions) {
                recreatePendingQuickActions = true;
                pendingQuickActions = false;
            }
            recreate();
            return;
        }
        resumed = true;
        if (batteryDialog != null && Setup.batteryUnrestricted(this)) {
            batteryDialog.dismiss();
            batteryDialog = null;
        }
        refreshPowerState();
        bluetooth.focus(hasWindowFocus() && !isInPictureInPictureMode());
        syncGuestDisplay();
        syncDisplayRefreshRate();
        if (quickActions != null) quickActions.setActive(!isInPictureInPictureMode());
        syncMic(hasWindowFocus() && !isInPictureInPictureMode());
        if (mac && panel != null) panel.reloadMacPrefs();
        if (mac) requestMetaKeys();
        if (mac && macControls != null) {
            macControls.reloadPrefs();
            macControls.updateHardwareKeyboard(getResources().getConfiguration());
        }
        if (panel != null && !isInPictureInPictureMode()) {
            inputFocus(panelHasFocus());
            openCameraLink();
        }
        updatePip();
        applyPanelBrightness();
        applyImmersiveMode();
        if (panel != null) panel.refreshGestureExclusion();
        syncPerformanceOverlay(isInPictureInPictureMode());
        registerLockReceiver();
        maybePinScreen();
        if (lockEntryPending) {
            lockEntryPending = false;
            if (lockScreen() && !isInPictureInPictureMode()) {
                android.app.KeyguardManager keyguard =
                        getSystemService(android.app.KeyguardManager.class);
                if (keyguard != null && keyguard.isKeyguardLocked())
                    lockEntryPending = true;
                else if (panel != null) panel.wakeGuest();
            }
        }
    }

    @Override
    protected void onSaveInstanceState(android.os.Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("pin_attempted", pinAttemptedThisVisit);
        out.putBoolean("pin_unpinned", unpinnedThisVisit);
        out.putBoolean("pending_quick_actions", pendingQuickActions || recreatePendingQuickActions);
        if (openedSize != null) out.putParcelable("desktop_opened_size", openedSize);
        out.putInt("desktop_opened_display", openedDisplay);
    }

    @Override
    protected void onPause() {
        resumed = false;
        if (visionKeyboard != null) visionKeyboard.close();
        bluetooth.focus(false);
        returnKey.cancel();
        inputFocus(false);
        volumeKeys.cancel();
        if (panel != null) panel.cancelTouches();
        if (bootHelp != null) bootHelp.hide();
        if (performance != null) performance.stop();
        View decor = getWindow().peekDecorView();
        if (decor != null) decor.removeCallbacks(reapplyImmersive);
        if (mic != null) mic.focus(false);
        pendingQuickActions = false;
        if (quickActions != null) quickActions.setActive(false);
        super.onPause();
    }

    private final VolumeKeys volumeKeys = new VolumeKeys() {
        @Override void delay(long ms) {
            if (ms >= 0) volumeHandler.postDelayed(this, ms);
            else volumeHandler.removeCallbacks(this);
        }
        @Override void key(int usage, boolean down) { link.key(usage, down); }
        @Override void chord(int... changes) { link.consumerChord(changes); }
    };

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        View decor = getWindow().peekDecorView();
        syncMic(resumed && hasFocus && !isInPictureInPictureMode());
        bluetooth.focus(resumed && hasFocus && !isInPictureInPictureMode());
        if (hasFocus) GuestClipboard.onPanelFocus(this);
        inputFocus(panelHasFocus() && resumed && !isInPictureInPictureMode());
        if (hasFocus) {
            if (decor != null) decor.removeCallbacks(releaseKeysIfUnfocused);
            applyPanelBrightness();
            if (pendingQuickActions) {
                pendingQuickActions = false;
                quickActions.show();
            } else floatWatchIfReady();
            applyImmersiveMode();
            if (panel != null) panel.refreshGestureExclusion();
            maybePinScreen();
        } else {
            returnKey.cancel();
            volumeKeys.cancel();
            if (!panelHasFocus() && panel != null) panel.cancelTouches();
            if (macControls != null) scheduleKeyRelease();
            if (decor != null) decor.removeCallbacks(reapplyImmersive);
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        started = true;
        startGeneration++;
        volumeHandler.removeCallbacks(stopLinkWhenLockSettles);
        linkRetiring = false;
        if (watch && panel != null && link != null) timerWake = new WatchTimerWake(this, panel, link);
        if (displayManager != null) {
            if (Build.VERSION.SDK_INT >= 36) registerDisplayListenerApi36();
            else displayManager.registerDisplayListener(displayListener, volumeHandler);
        }
        if (Build.VERSION.SDK_INT >= 29) registerThermalListener();
        android.content.IntentFilter powerSaveFilter = new android.content.IntentFilter(android.os.PowerManager.ACTION_POWER_SAVE_MODE_CHANGED);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(powerSaveMode, powerSaveFilter, android.content.Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(powerSaveMode, powerSaveFilter);
        registerLockReceiver();
        refreshPowerState();
        if (orientationLock != null) orientationLock.start();
        android.view.Display startDisplay = currentDisplay();
        lastDisplayRotationState = displayRotationState(startDisplay);
        if (panel != null && !mac && !watch) panel.syncRotation();
        syncDisplayRefreshRate(startDisplay);
        final android.content.Context app = getApplicationContext();
        final PanelLink startLink = link;
        final int generation = startGeneration;
        startLink.ringer(audio.getRingerMode() == android.media.AudioManager.RINGER_MODE_NORMAL);
        AudioLink held = BackgroundService.takeAudio();
        final AudioLink startSound = held != null ? held : new AudioLink();
        sound = startSound;
        syncGuestDisplay();
        if (!watch) {
            getSystemService(android.hardware.input.InputManager.class).registerInputDeviceListener(inputDevices, volumeHandler);
            inputDevicesChanged();
        }
        new Thread(() -> {
            if (Kernel.ended()) Kernel.awaitPhantomKill(Kernel.generation(), 1500);
            if (!defaultPasswordAnswered(app, startLink, generation)) return;
            boolean first = Setup.firstBoot(app);
            BootStats previous = Kernel.stats;
            synchronized (Kernel.class) {
                if (bootAbandoned()) return;
                Kernel.DisplayFailure failure = Kernel.displayFailure();
                if (failure != null) {
                    end.onFailure(failure.ran, false, failure.detail);
                    return;
                }
                Kernel.State state = Kernel.needsSetup(app) ? Kernel.State.NEEDS_SETUP : Kernel.boot(app);
                if (state == Kernel.State.NEEDS_SETUP) {
                    runOnUiThread(() -> openSetup(startLink, generation));
                    return;
                }
                if (state != Kernel.State.RUNNING) {
                    BackgroundService.stop();
                    boolean gpu = state == Kernel.State.FAILED && Kernel.gpuRequired();
                    runOnUiThread(() -> showBootFailure(startLink, generation, state, gpu));
                    return;
                }
                if (bootAbandoned()) return;
                BackgroundService.start(app);
                panel.clearFailure(first || Kernel.started());
                if (vision)
                    panel.setStatus(getString(R.string.vision_wait),
                            getString(R.string.vision_start_warning) + "\n" + getString(R.string.vision_wait_detail));
                else if (first)
                    panel.setStatus(app.getString(R.string.status_first_boot), app.getString(R.string.status_first_boot_detail));
            }
            if (Device.current(app) == Device.MAC) {
                IosFiles.rootsChanged(app);
                runOnUiThread(() -> {
                    if (link == startLink && !startLink.stopped() && !isFinishing() && !isDestroyed())
                        syncGuestDisplay();
                });
            }
            MicLink.available(app);
            runOnUiThread(() -> {
                if (!bootCallbackCurrent(startLink, generation)) return;
                guestBooted = true;
                syncMic(resumed && hasWindowFocus() && !isInPictureInPictureMode());
            });
            BootStats current = Kernel.stats;
            panel.observe(startLink, current, previous != current);
            if (orientationLock != null) orientationLock.onBootObserved(current, previous != current);
            startLink.start(PanelLink.socketPath(app));
            if (!vision) startSound.start(app, AudioLink.socketPath(app));
            if (homeReady != null) {
                synchronized (homeReady) {
                    if (!startLink.stopped() && !linkRetiring) homeReady.start();
                }
            }
        }, "boot").start();
        if (!isInPictureInPictureMode()) openCameraLink();
        haptics = HapticLink.open(this, startSound::outputLatencyMs);
        volume = new VolumeLink(new java.io.File(Kernel.home(this), "volume.sock").getPath(),
                this::onGuestVolume, mac ? this::syncMacVolume : this::decideReturn);
        linkDecided = false;
        volume.start();
        audio.registerAudioDeviceCallback(deviceCallback, volumeHandler);
        volumeHandler.postDelayed(volumePoll, 1000);
        android.content.IntentFilter ringer = new android.content.IntentFilter(android.media.AudioManager.RINGER_MODE_CHANGED_ACTION);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(ringerMode, ringer, android.content.Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(ringerMode, ringer);
        registerOplusStylusReceiver();
        if (external != null) external.start();
        if (Device.current(this).iphone()) motionLink = MotionLink.start(this);
        Device cur = Device.current(this);
        if (cur.ios() || cur == Device.MAC) LocationLink.start(this);
        CellularLink.start(this);
        if (Device.current(this).ios()) SendToAndroid.start(this);
    }

    private boolean bootCallbackCurrent(PanelLink startLink, int generation) {
        return link == startLink && !linkRetiring && generation == startGeneration
                && started && !isFinishing() && !isDestroyed();
    }

    private BootstrapPassword passwordWarning;
    private java.util.concurrent.CompletableFuture<Boolean> passwordAnswer;

    private boolean defaultPasswordAnswered(android.content.Context app, PanelLink startLink, int generation) {
        java.io.File root = new java.io.File(Kernel.home(app), "root");
        if (!BootstrapAccounts.usesDefaultPassword(root) || Kernel.displayFailure() != null || Setup.needed(app)
                || Kernel.running(app)) return true;
        java.util.concurrent.CompletableFuture<Boolean> answer = new java.util.concurrent.CompletableFuture<>();
        runOnUiThread(() -> {
            if (!bootCallbackCurrent(startLink, generation)) {
                answer.complete(false);
                return;
            }
            passwordAnswer = answer;
            passwordWarning = new BootstrapPassword(this, root);
            passwordWarning.warn(() -> answer.complete(true));
        });
        return answer.join();
    }

    private void openSetup(PanelLink startLink, int generation) {
        if (!bootCallbackCurrent(startLink, generation)) return;
        if (WatchActivity.companion) {
            android.widget.Toast.makeText(this, R.string.companion_failed, android.widget.Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        startActivity(new android.content.Intent(this, SetupActivity.class)
                .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK
                        | android.content.Intent.FLAG_ACTIVITY_CLEAR_TASK));
        finish();
    }

    private void showBootFailure(PanelLink startLink, int generation,
            Kernel.State state, boolean gpu) {
        if (!bootCallbackCurrent(startLink, generation)) return;
        if (WatchActivity.companion) {
            android.widget.Toast.makeText(this, R.string.companion_failed, android.widget.Toast.LENGTH_LONG).show();
            finish();
            return;
        }
        Device device = Device.current(this);
        String detail;
        if (state == Kernel.State.NO_FIRMWARE)
            detail = getString(R.string.first_boot_no_firmware);
        else if (device == Device.VISION && Kernel.visionPreparationFailed())
            detail = getString(R.string.vision_prepare_failed);
        else if (device == Device.VISION && gpu)
            detail = getString(R.string.vision_gpu_required);
        else if (gpu)
            detail = device.words(getString(R.string.gpu_start_failed)).toString();
        else
            detail = getString(R.string.settings_title) + " → " + getString(R.string.settings_logs);
        panel.showFailure(device.words(getString(R.string.status_failed)).toString(), detail);
        if (gpu) {
            startActivity(new android.content.Intent(this, SetupActivity.class).putExtra(SetupActivity.GPU_STEP, true)
                    .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK
                            | android.content.Intent.FLAG_ACTIVITY_CLEAR_TASK));
            finish();
        }
    }

    private final android.content.BroadcastReceiver ringerMode = new android.content.BroadcastReceiver() {
        @Override
        public void onReceive(android.content.Context context, android.content.Intent intent) {
            link.ringer(audio.getRingerMode() == android.media.AudioManager.RINGER_MODE_NORMAL);
        }
    };

    private final android.content.BroadcastReceiver powerSaveMode = new android.content.BroadcastReceiver() {
        @Override
        public void onReceive(android.content.Context context, android.content.Intent intent) {
            powerSave = powerManager != null && powerManager.isPowerSaveMode();
            syncDisplayRefreshRate();
        }
    };

    private final Runnable volumePoll = new Runnable() {
        @Override
        public void run() {
            panel.sampleFrames();
            syncDisplayRefreshRate();
            if (bootHelp != null && resumed && !isInPictureInPictureMode()) bootHelp.update();
            float v = audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC) / (float) maxVolume;
            boolean landing = android.os.SystemClock.uptimeMillis() - guestAt < 1500;
            if (linkDecided && volumeAtHide < 0 && !landing
                    && VolumeSync.hasChanged(v, sentVolume, maxVolume)) {
                sentVolume = v;
                saveSentVolume(v);
                if (mac) guestVolume = v;
                VolumeLink l = volume;
                if (l != null) l.set(v);
            }
            volumeHandler.postDelayed(this, 1000);
        }
    };

    private final android.media.AudioDeviceCallback deviceCallback = new android.media.AudioDeviceCallback() {
        @Override public void onAudioDevicesAdded(android.media.AudioDeviceInfo[] added) { update(); }
        @Override public void onAudioDevicesRemoved(android.media.AudioDeviceInfo[] removed) { update(); }
        private void update() {
            if (!watch && !mac && sound != null) sound.devicesChanged(MainActivity.this);
            if (mac || watch) applyGuestVolume();
        }
    };

    @Override
    public void onRequestPermissionsResult(int request, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(request, permissions, results);
        if (request == CameraLink.REQUEST && camera != null)
            camera.permissionResult(results.length != 0 && results[0] == android.content.pm.PackageManager.PERMISSION_GRANTED);
        else if (request == LocationLink.REQUEST) {
            Device cur = Device.current(this);
            if (cur.ios() || cur == Device.MAC)
                LocationLink.start(this);
            if (cur == Device.MAC)
                WifiLink.refresh();
        } else if (request == BluetoothPower.PERMISSION)
            bluetooth.permissionResult(results.length > 0);
        else if (request == BluetoothPairing.PERMISSION)
            bluetooth.pairing.permissionResult(results.length > 0
                    && results[0] == android.content.pm.PackageManager.PERMISSION_GRANTED);
    }

    @Override
    protected void onActivityResult(int request, int result, android.content.Intent data) {
        super.onActivityResult(request, result, data);
        if (request == BluetoothPower.ENABLE) bluetooth.enableResult(result == RESULT_OK);
        else if (request == BluetoothPairing.DISCOVERABLE) bluetooth.pairing.result(result);
    }

    private void syncMacVolume() {
        volumeAtHide = -1;
        float v = audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC) / (float) maxVolume;
        sentVolume = v;
        saveSentVolume(v);
        muteReplay = true;
        guestVolume = v;
        VolumeLink l = volume;
        if (l != null) l.set(v);
        linkDecided = true;
    }

    private void decideReturn() {
        muteReplay = false;
        int step = audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC);
        int atHide = volumeAtHide;
        volumeAtHide = -1;
        try {
            int known;
            if (atHide >= 0) known = atHide;
            else if (sentVolume >= 0) known = Math.round(sentVolume * maxVolume);
            else return;
            if (step == known) return;
            muteReplay = true;
            guestVolume = step / (float) maxVolume;
            sentVolume = guestVolume;
            saveSentVolume(guestVolume);
            VolumeLink l = volume;
            if (l != null) l.set(guestVolume);
        } finally {
            linkDecided = true;
        }
    }

    private void saveSentVolume(float v) {
        getSharedPreferences("volume", MODE_PRIVATE).edit().putFloat("sent", v).apply();
    }

    private void onGuestVolume(float v, boolean replay) {
        if (replay) {
            if (muteReplay) {
                muteReplay = false;
                return;
            }
        } else if (muteReplay) {
            muteReplay = false;
        }
        guestVolume = v;
        guestAt = android.os.SystemClock.uptimeMillis();
        float applied = VolumeSync.quantize(v, maxVolume);
        sentVolume = applied;
        saveSentVolume(applied);
        applyGuestVolume();
    }

    private void applyGuestVolume() {
        if (!linkDecided) return;
        float v = guestVolume;
        if (v < 0) return;
        int step = VolumeSync.toStep(v, maxVolume);
        if (audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC) != step)
            audio.setStreamVolume(android.media.AudioManager.STREAM_MUSIC, step, 0);
    }

    private static final long LOCK_SETTLE_CHECK_MS = 1000;

    private boolean linkRetiring;
    private int startGeneration;

    private long lockRetiringSince;

    private final Runnable stopLinkWhenLockSettles = this::stopLinkWhenLockSettles;

    private void stopLinkWhenLockSettles() {
        if (started || isDestroyed()) return;
        boolean pending = panel != null && panel.guestLockPending();
        long retiringFor = android.os.SystemClock.uptimeMillis() - lockRetiringSince;
        if (LockScreen.lockLinkMayRetire(pending, retiringFor)) stopLink();
        else volumeHandler.postDelayed(stopLinkWhenLockSettles, LOCK_SETTLE_CHECK_MS);
    }

    private void stopLink() {
        linkRetiring = false;
        link.stop();
        newLink();
    }

    private void newLink() {
        link = new PanelLink(panel, this, gamepad);
        OrientationLockSync lock = orientationLock;
        if (lock != null) link.onPress(lock::onUserPress);
        panel.setLink(link);
    }

    private Device windowDevice;
    private android.graphics.Point openedSize;
    private int openedDisplay = -1;

    private void desktopArrived() {
        int display = DesktopWindow.desktopDisplay(this);
        android.graphics.Point now = DesktopWindow.openedSize(this);
        int[] o = DesktopShape.openedOn(display, openedDisplay,
                openedSize == null ? null : new int[] {openedSize.x, openedSize.y},
                now == null ? null : new int[] {now.x, now.y});
        openedDisplay = display;
        openedSize = o == null ? null : new android.graphics.Point(o[0], o[1]);
    }

    @Override
    protected void onStop() {
        Kernel.DisplayFailure failure = displayedFailure;
        if (failure != null && Kernel.onEnd == end)
            failure.leave(isChangingConfigurations() || recreatingAfterRestart);
        if (timerWake != null) { timerWake.stop(); timerWake = null; }
        if (windowDevice != null) {
            int what = DesktopWindow.left(this, windowDevice, openedSize);
            if (openedSize != null
                    && DesktopShape.openedAfter(what, new int[] {openedSize.x, openedSize.y}) == null)
                openedSize = null;
        }
        started = false;
        if (passwordWarning != null) {
            passwordWarning.dismiss();
            passwordWarning = null;
            passwordAnswer.complete(false);
        }
        lockEntryPending = true;
        if (panel != null) {
            if (lockScreen() && !isInPictureInPictureMode() && !isChangingConfigurations())
                panel.lockGuest();
        }
        unregisterLockReceiver();
        bluetooth.stop();
        guestBooted = false;
        if (mic != null) { mic.focus(false); mic = null; }
        View decor = getWindow().peekDecorView();
        if (decor != null) decor.removeCallbacks(releaseKeysIfUnfocused);
        if (macControls != null) macControls.releaseAllKeys();
        volumeKeys.cancel();
        if (motionLink != null) { motionLink.release(); motionLink = null; }
        LocationLink.stopFor(this);
        CellularLink.stopFor(this);
        if (displayManager != null) displayManager.unregisterDisplayListener(displayListener);
        if (Build.VERSION.SDK_INT >= 29) unregisterThermalListener();
        lastDisplayRotationState = -1;
        if (orientationLock != null) orientationLock.stop();
        if (camera != null) camera.pause();
        if (haptics != null) { haptics.close(); haptics = null; }
        volumeHandler.removeCallbacks(volumePoll);
        volumeAtHide = audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC);
        panel.sampleFrames();
        audio.unregisterAudioDeviceCallback(deviceCallback);
        unregisterReceiver(ringerMode);
        unregisterOplusStylusReceiver();
        unregisterReceiver(powerSaveMode);
        if (!watch) {
            getSystemService(android.hardware.input.InputManager.class).unregisterInputDeviceListener(inputDevices);
            inputFocus(false);
        }
        if (volume != null) volume.stop();
        if (sound != null && !(visible == self && BackgroundService.keepAudio(sound, isChangingConfigurations()))) sound.stop();
        if (panel != null && panel.guestLockPending()) {
            linkRetiring = true;
            lockRetiringSince = android.os.SystemClock.uptimeMillis();
            volumeHandler.postDelayed(stopLinkWhenLockSettles, LOCK_SETTLE_CHECK_MS);
        } else {
            stopLink();
        }
        if (homeReady != null) homeReady.stop();
        if (external != null) external.stop();
        hasSyncedRefresh = false;
        powerSave = false;
        thermalStatus = 0;
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        volumeHandler.removeCallbacks(stopLinkWhenLockSettles);
        if (panel != null) panel.cancelGuestLock();
        if (linkRetiring) stopLink();
        if (phone) getSharedPreferences("panel", MODE_PRIVATE)
                .unregisterOnSharedPreferenceChangeListener(lockPrefChanged);
        unregisterLockReceiver();
        if (visible == self) visible = null;
        self.clear();
        if (Kernel.onEnd == end) Kernel.onEnd = null;
        if (camera != null) { camera.close(); camera = null; }
        if (keyCapture != null) { keyCapture.stop(); keyCapture = null; }
        if (batteryDialog != null) { batteryDialog.dismiss(); batteryDialog = null; }
        if (mac && isFinishing()) ExternalDisplay.setLaunchDisplayId(android.view.Display.DEFAULT_DISPLAY);
        super.onDestroy();
    }
}
