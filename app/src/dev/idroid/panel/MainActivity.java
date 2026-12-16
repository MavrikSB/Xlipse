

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

public final class MainActivity extends Activity {
    static final String ACTION_MAC_RESTARTED = "dev.idroid.panel.MAC_RESTARTED";
    private static final long IMMERSIVE_REHIDE_DELAY_MS = 2000;

    private PanelLink link;
    private MicLink mic;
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
    private GuestQuickActions quickActions;
    private PerformanceOverlay performance;
    private HomeReady homeReady;
    private OrientationLockSync orientationLock;
    private int appliedOrientation = android.content.pm.ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED;
    private DisplayManager displayManager;
    private final DisplayManager.DisplayListener displayListener = new DisplayManager.DisplayListener() {
        @Override public void onDisplayAdded(int displayId) { }
        @Override public void onDisplayRemoved(int displayId) { }
        @Override public void onDisplayChanged(int displayId) {
            if (panel == null || mac || watch) return;
            android.view.Display d = panel.getDisplay();
            if (d != null && d.getDisplayId() != displayId) return;
            panel.syncRotation();
        }
    };
    private Kernel.EndListener end;
    private BootHelp bootHelp;
    private boolean watch;
    private boolean mac;
    private android.widget.FrameLayout macRoot;
    private int lastDensityDpi;
    private MacControls macControls;
    private MacExternalDisplay macExternal;
    private final ReturnKey returnKey = new ReturnKey();
    private Thread bootWatch;
    private int bootWatched = -1;
    private final java.lang.ref.WeakReference<MainActivity> self = new java.lang.ref.WeakReference<>(this);
    private static java.lang.ref.WeakReference<MainActivity> visible;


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
        return all;
    }

    private android.view.View withMacControls(PanelView panel) {
        android.widget.FrameLayout all = new android.widget.FrameLayout(this);
        macRoot = all;
        all.addView(panel);
        macExternal = new MacExternalDisplay(this, panel,
                (available, active, label) -> {
                    if (macControls != null) macControls.setExternalDisplay(available, active, label);
                },
                event -> macControls != null && macControls.handleKeyEvent(event),
                this::scheduleKeyRelease);
        macControls = newMacControls();
        all.addView(macControls);
        return all;
    }

    private MacControls newMacControls() {
        MacControls controls = new MacControls(this, () -> link);
        if (macExternal != null) controls.setOnExternalToggle(macExternal::toggle);
        controls.setOnBarChange(() -> syncPerformanceOverlay(isInPictureInPictureMode()));
        return controls;
    }

    private void syncMacDisplay() {
        if (!mac) return;
        int displayId = MacExternalDisplay.activityDisplayId(this);
        MacExternalDisplay.setLaunchDisplayId(displayId);
        setRequestedOrientation(displayId == android.view.Display.DEFAULT_DISPLAY
                ? android.content.pm.ActivityInfo.SCREEN_ORIENTATION_SENSOR_LANDSCAPE
                : android.content.pm.ActivityInfo.SCREEN_ORIENTATION_UNSPECIFIED);
        if (macExternal != null) macExternal.onActivityDisplayChanged();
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
        if (macExternal != null) macExternal.refreshState();
    }

    private final Runnable releaseKeysIfUnfocused = () -> {
        if (macControls == null) return;
        if (!hasWindowFocus() && (macExternal == null || !macExternal.hasWindowFocus())) {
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
        super.attachBaseContext(AppLanguage.wrap(base));
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        if (UnsupportedActivity.turnAway(this)) return;
        visible = self;
        if (!Device.current(this).ios()) WifiLink.stop();
        if (Setup.needed(this)) {
            startActivity(new android.content.Intent(this, SetupActivity.class));
            finish();
            return;
        }
        if (BootMenuActivity.show(this, savedInstanceState)) return;
        displayManager = getSystemService(DisplayManager.class);
        BatteryLink.start(this);
        TorchLink.start(this);
        if (Device.current(this).ios()) WifiLink.start(this);
        end = restart -> {
            if (!restart) {
                runOnUiThread(this::finishAndRemoveTask);
                return;
            }
            if (mac) MacExternalDisplay.setLaunchDisplayId(MacExternalDisplay.activityDisplayId(this));
            android.content.Context app = getApplicationContext();
            Kernel.boot(app);
            runOnUiThread(() -> {
                if (!isFinishing() && !isDestroyed()) recreate();
            });
        };
        Kernel.onEnd = end;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        if (Build.VERSION.SDK_INT >= 28) configureDisplayCutout();
        if (Build.VERSION.SDK_INT >= 30) getWindow().setDecorFitsSystemWindows(false);

        audio = getSystemService(android.media.AudioManager.class);
        maxVolume = Math.max(1, audio.getStreamMaxVolume(android.media.AudioManager.STREAM_MUSIC));
        sentVolume = getSharedPreferences("volume", MODE_PRIVATE).getFloat("sent", -1);
        Device device = Device.current(this);
        if (device == Device.PHONE) BluetoothLink.start(this);
        watch = device == Device.WATCH;
        mac = device == Device.MAC;
        lastDensityDpi = getResources().getConfiguration().densityDpi;
        if (mac) {
            syncMacDisplay();
        } else if (watch) {
            setRequestedOrientation(android.content.pm.ActivityInfo.SCREEN_ORIENTATION_PORTRAIT);
        } else {
            orientationLock = new OrientationLockSync(this, device, this::syncRequestedOrientation,
                    () -> panel != null && panel.orientationSettled(),
                    () -> { if (panel != null) panel.resyncOrientation(); });
        }
        panel = new PanelView(this);
        if (orientationLock != null) {
            panel.onOrientationResynced(orientationLock::onOrientationSettled);
            applyRequestedOrientation(orientationLock.initialRequestedOrientation());
        }
        link = new PanelLink(panel, this);
        panel.setLink(link);
        if (device.ios()) LocationLink.ask(this);
        if (device.ios()) {
            homeReady = new HomeReady(this, panel, new GuestShare(this, device.home(this)), () -> {
                if (orientationLock != null) orientationLock.onHomeReady();
            });
        }
        android.widget.FrameLayout root = new android.widget.FrameLayout(this);
        android.view.View content;
        if (watch) content = withWatchCase(panel);
        else if (mac) {
            content = withMacControls(panel);
            macControls.reloadPrefs();
            macControls.updateHardwareKeyboard(getResources().getConfiguration());
        } else if (device == Device.PAD) content = panel.withZoomButton();
        else content = Build.VERSION.SDK_INT >= 30 ? aboveNavigationBar(panel) : panel;
        root.addView(content, new android.widget.FrameLayout.LayoutParams(
                android.widget.FrameLayout.LayoutParams.MATCH_PARENT,
                android.widget.FrameLayout.LayoutParams.MATCH_PARENT));
        performance = new PerformanceOverlay(this, panel);
        android.widget.FrameLayout.LayoutParams overlayParams = new android.widget.FrameLayout.LayoutParams(
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT,
                android.widget.FrameLayout.LayoutParams.WRAP_CONTENT);
        overlayParams.gravity = android.view.Gravity.TOP | android.view.Gravity.CENTER_HORIZONTAL;
        root.addView(performance, overlayParams);
        setContentView(root);
        if (device == Device.PHONE && hasPip(this)) panel.onLayout(this::updatePip);
        if (Build.VERSION.SDK_INT >= 30) installImmersiveInsetsListener();
        applyImmersiveMode();
        if (Build.VERSION.SDK_INT >= 34) followBackGestures();
        else if (Build.VERSION.SDK_INT >= 33) takeBack();
        if (!watch) Installer.recover(this);
        if (savedInstanceState == null) Installer.handle(this, getIntent());
        if (device == Device.PHONE) {
            quickActions = new GuestQuickActions(this, panel);
            bootHelp = new BootHelp(this);
        }
        if (savedInstanceState == null) handleQuickActions(getIntent());
        UpdateCheck.onLaunch(this);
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

    void pressHome() {
        if (link == null || mac || !panel.showsIos()) return;
        link.key(PanelLink.USAGE_HOME, true);
        link.key(PanelLink.USAGE_HOME, false);
    }

    private void backWithoutGesture() {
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

    private void backUnseen() {
        if (mac || !panel.showsIos()) {
            backWithoutGesture();
            return;
        }
        int edge = panel.takenEdge();
        if (edge == PanelView.EDGE_RIGHT || (edge == PanelView.EDGE_NONE && hasBackButton())) backWithoutGesture();
    }

    private boolean hasBackButton() {
        if (Build.VERSION.SDK_INT < 29) return true;
        int id = getResources().getIdentifier("config_navBarInteractionMode", "integer", "android");
        return id != 0 && getResources().getInteger(id) != 2;
    }

    @android.annotation.TargetApi(34)
    private void followBackGestures() {
        getOnBackInvokedDispatcher().registerOnBackInvokedCallback(OnBackInvokedDispatcher.PRIORITY_DEFAULT,
                new OnBackAnimationCallback() {
                    private boolean following;
                    private boolean fromLeft;

                    @Override
                    public void onBackStarted(BackEvent e) {
                        fromLeft = !mac && e.getSwipeEdge() == BackEvent.EDGE_LEFT;
                        following = fromLeft && panel.backStart(e.getTouchX(), e.getTouchY());
                    }

                    @Override
                    public void onBackProgressed(BackEvent e) {
                        if (following) panel.backMove(e.getTouchX(), e.getTouchY());
                    }

                    @Override
                    public void onBackCancelled() {
                        if (following) panel.backEnd(false);
                        following = fromLeft = false;
                    }

                    @Override
                    public void onBackInvoked() {
                        boolean wasFollowing = following, wasFromLeft = fromLeft;
                        following = fromLeft = false;
                        if (wasFollowing) panel.backEnd(true);
                        else if (!wasFromLeft || !panel.showsIos()) backWithoutGesture();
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
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (mac && e.getKeyCode() == KeyEvent.KEYCODE_BACK
                && (e.isFromSource(InputDevice.SOURCE_MOUSE) || e.isFromSource(InputDevice.SOURCE_TOUCHPAD))) {
            return true;
        }
        if (e.getKeyCode() == KeyEvent.KEYCODE_BACK) {
            if (e.getAction() == KeyEvent.ACTION_UP && !e.isCanceled()) backUnseen();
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
                    volumeKey(e.getKeyCode() == KeyEvent.KEYCODE_VOLUME_UP, e.getAction() == KeyEvent.ACTION_DOWN);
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

    @android.annotation.TargetApi(28)
    private void configureDisplayCutout() {
        WindowManager.LayoutParams attrs = getWindow().getAttributes();
        attrs.layoutInDisplayCutoutMode = Build.VERSION.SDK_INT >= 30
                ? WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_ALWAYS
                : WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES;
        getWindow().setAttributes(attrs);
    }

    static final String NAV_BAR = "navigation-bar";

    private boolean keepsNavigationBar() {
        return Build.VERSION.SDK_INT >= 30 && Device.current(this) == Device.PHONE
                && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(NAV_BAR, false);
    }

    @android.annotation.TargetApi(30)
    private View aboveNavigationBar(PanelView panel) {
        android.widget.FrameLayout root = new android.widget.FrameLayout(this);
        root.setBackgroundColor(0xff000000);
        root.addView(panel);
        root.setOnApplyWindowInsetsListener((v, insets) -> {
            android.graphics.Insets nav = keepsNavigationBar()
                    ? insets.getInsets(WindowInsets.Type.navigationBars()) : android.graphics.Insets.NONE;
            v.setPadding(nav.left, 0, nav.right, nav.bottom);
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
        if (hide != shownBarsApplied) {
            shownBarsApplied = hide;
            View decor = getWindow().peekDecorView();
            if (decor != null) decor.requestApplyInsets();
        }
    }

    private int shownBarsApplied;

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
    private boolean resumed;

    static boolean hasPip(android.content.Context c) {
        return c.getPackageManager().hasSystemFeature(android.content.pm.PackageManager.FEATURE_PICTURE_IN_PICTURE);
    }

    private boolean wantsPip() {
        return Device.current(this) == Device.PHONE && getSharedPreferences("panel", MODE_PRIVATE).getBoolean(PIP, false);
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

    @Override
    protected void onUserLeaveHint() {
        super.onUserLeaveHint();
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
            setRequestedOrientation(orientation);
        }
    }

    private void syncPerformanceOverlay(boolean inPip) {
        if (performance == null) return;
        boolean hidden = !resumed || inPip
                || (macControls != null && macControls.isBarOpen());
        performance.sync(hidden);
    }
    @Override
    public void onPictureInPictureModeChanged(boolean small, android.content.res.Configuration config) {
        super.onPictureInPictureModeChanged(small, config);

        if (mic != null) mic.focus(!small && resumed && hasWindowFocus());
        if (panel == null) return;
        if (quickActions != null) quickActions.setActive(resumed && !small);
        if (small) {
            if (bootHelp != null) bootHelp.hide();
            syncPerformanceOverlay(true);
            panel.cancelTouches();
            if (camera != null) camera.pause();
            getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            if (panel.isPanelOn()) getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
            if (orientationLock != null) applyRequestedOrientation(orientationLock.currentRequestedOrientation());
            if (resumed) {
                openCameraLink();
                applyImmersiveMode();
                updatePip();
                syncPerformanceOverlay(false);
            }
        }
    }

    @Override
    public void onConfigurationChanged(Configuration newConfig) {
        super.onConfigurationChanged(newConfig);
        if (link != null) link.refreshDisplayRotation();
        if (motionLink != null) motionLink.refreshDisplay(this);
        syncMacDisplay();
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
        if (panel != null) panel.applyBrightness(this);
        else WindowBrightness.apply(this);
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (!isFinishing() && AppLanguage.needsRefresh(this)) {
            recreate();
            return;
        }
        resumed = true;
        syncMacDisplay();
        if (quickActions != null) quickActions.setActive(!isInPictureInPictureMode());
        if (mic != null) mic.focus(hasWindowFocus() && !isInPictureInPictureMode());
        if (mac && panel != null) panel.reloadMacPrefs();
        if (mac && macControls != null) {
            macControls.reloadPrefs();
            macControls.updateHardwareKeyboard(getResources().getConfiguration());
        }
        if (panel != null && !isInPictureInPictureMode()) openCameraLink();
        updatePip();
        applyPanelBrightness();
        applyImmersiveMode();
        syncPerformanceOverlay(isInPictureInPictureMode());
    }

    @Override
    protected void onPause() {
        resumed = false;
        returnKey.cancel();
        if (bootHelp != null) bootHelp.hide();
        if (performance != null) performance.stop();
        View decor = getWindow().peekDecorView();
        if (decor != null) decor.removeCallbacks(reapplyImmersive);
        if (mic != null) mic.focus(false);
        pendingQuickActions = false;
        if (quickActions != null) quickActions.setActive(false);
        super.onPause();
    }

    private boolean volUpHeld, volDownHeld, chord, iosVolUp, iosVolDown;

    private void volumeKey(boolean up, boolean down) {
        if (up) volUpHeld = down; else volDownHeld = down;
        if (chord) {
            if (!down && iosVolUp) {
                link.key(PanelLink.USAGE_POWER, false);
                link.key(PanelLink.USAGE_VOLUME_UP, false);
                iosVolUp = false;
            }
            if (!volUpHeld && !volDownHeld) chord = false;
            return;
        }
        if (down && volUpHeld && volDownHeld) {
            chord = true;
            if (iosVolDown) link.key(PanelLink.USAGE_VOLUME_DOWN, false);
            iosVolDown = false;
            if (!iosVolUp) link.key(PanelLink.USAGE_VOLUME_UP, true);
            iosVolUp = true;
            link.key(PanelLink.USAGE_POWER, true);
            return;
        }
        link.key(up ? PanelLink.USAGE_VOLUME_UP : PanelLink.USAGE_VOLUME_DOWN, down);
        if (up) iosVolUp = down; else iosVolDown = down;
    }

    @Override
    public void onWindowFocusChanged(boolean hasFocus) {
        super.onWindowFocusChanged(hasFocus);
        View decor = getWindow().peekDecorView();
        if (mic != null) mic.focus(resumed && hasFocus && !isInPictureInPictureMode());
        if (hasFocus) GuestClipboard.onPanelFocus(this);
        if (hasFocus) {
            if (decor != null) decor.removeCallbacks(releaseKeysIfUnfocused);
            applyPanelBrightness();
            if (pendingQuickActions) {
                pendingQuickActions = false;
                quickActions.show();
            }
            applyImmersiveMode();
        } else {
            returnKey.cancel();
            if (macControls != null) scheduleKeyRelease();
            if (decor != null) decor.removeCallbacks(reapplyImmersive);
        }
    }

    @Override
    protected void onStart() {
        super.onStart();
        if (displayManager != null && !mac && !watch) displayManager.registerDisplayListener(displayListener, volumeHandler);
        if (orientationLock != null) orientationLock.start();
        if (panel != null && !mac && !watch) panel.syncRotation();
        final android.content.Context app = getApplicationContext();
        final PanelLink startLink = link;
        startLink.ringer(audio.getRingerMode() == android.media.AudioManager.RINGER_MODE_NORMAL);
        final AudioLink startSound = new AudioLink();
        sound = startSound;
        syncMacDisplay();
        new Thread(() -> {
            boolean first = Setup.firstBoot(app);
            panel.handOffEarly(!first && Device.current(app).ios());
            BootStats previous = Kernel.stats;
            Kernel.State state = Kernel.boot(app);

            if (state == Kernel.State.RUNNING && MicLink.available(app)) {
                runOnUiThread(() -> {
                    if (link != startLink) return;
                    mic = new MicLink(this);
                    mic.focus(resumed && hasWindowFocus() && !isInPictureInPictureMode());
                });
            }
            BootStats current = Kernel.stats;
            panel.observe(startLink, current, previous != current);
            if (orientationLock != null) orientationLock.onBootObserved(current, previous != current);
            if (state != Kernel.State.FAILED) {
                startLink.start(PanelLink.socketPath(app));
                startSound.start(AudioLink.socketPath(app));
            }
            if (homeReady != null) {


                synchronized (homeReady) {
                    if (!startLink.stopped()) homeReady.start();
                }
            }
            if (state == Kernel.State.FAILED) {
                panel.setStatus(Device.current(app).words(app.getString(R.string.status_failed)).toString(),
                        Kernel.gpuRequired() ? Device.current(app).words(app.getString(R.string.gpu_required)).toString()
                                : app.getString(R.string.status_failed_detail));


                if (Kernel.gpuRequired()) runOnUiThread(() -> {
                    if (isFinishing() || isDestroyed()) return;
                    startActivity(new android.content.Intent(app, SetupActivity.class).putExtra(SetupActivity.GPU_STEP, true)
                            .addFlags(android.content.Intent.FLAG_ACTIVITY_NEW_TASK
                                    | android.content.Intent.FLAG_ACTIVITY_CLEAR_TASK));
                    finish();
                });
            } else if (first) {
                panel.clearFailure();
                panel.setStatus(app.getString(R.string.status_first_boot), app.getString(R.string.status_first_boot_detail));
            }
            else if (Kernel.started())
                panel.clearFailure();
            if (state == Kernel.State.RUNNING) BackgroundService.start(app);
            else BackgroundService.stop();
            if (state == Kernel.State.RUNNING && Kernel.started()) watchBoot(app);
        }, "boot").start();
        if (!isInPictureInPictureMode()) openCameraLink();
        haptics = HapticLink.open(this);
        volume = new VolumeLink(new java.io.File(Kernel.home(this), "volume.sock").getPath(),
                this::onGuestVolume, mac ? this::syncMacVolume : this::decideReturn);
        linkDecided = false;
        volume.start();


        if (mac || watch) audio.registerAudioDeviceCallback(deviceCallback, volumeHandler);
        volumeHandler.postDelayed(volumePoll, 1000);
        android.content.IntentFilter ringer = new android.content.IntentFilter(android.media.AudioManager.RINGER_MODE_CHANGED_ACTION);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(ringerMode, ringer, android.content.Context.RECEIVER_NOT_EXPORTED);
        else registerReceiver(ringerMode, ringer);
        if (macExternal != null) macExternal.start();
        if (Device.current(this) == Device.PHONE) motionLink = MotionLink.start(this);
        if (Device.current(this).ios()) LocationLink.start(this);

        if (Device.current(this).ios()) SendToAndroid.start(this);
    }

    private final android.content.BroadcastReceiver ringerMode = new android.content.BroadcastReceiver() {
        @Override
        public void onReceive(android.content.Context context, android.content.Intent intent) {
            link.ringer(audio.getRingerMode() == android.media.AudioManager.RINGER_MODE_NORMAL);
        }
    };

    private void watchBoot(android.content.Context app) {
        final int boot = Kernel.generation();
        if (bootWatch != null && bootWatch.isAlive() && bootWatched == boot) return;
        bootWatched = boot;


        final java.lang.ref.WeakReference<MainActivity> owner = self;
        bootWatch = new Thread(() -> {
            for (int i = 0; i < 150; i++) {
                android.os.SystemClock.sleep(2000);
                if (Kernel.generation() != boot) return;
                if (Gpu.feedbackRefused(app)) {
                    android.util.Log.w("iDroid", "backboardd's pipelines are refused on the Xclipse GPU paths: back to the safe paths");
                    Gpu.setFeedbackPaths(app, false);
                    runOnUiThread(() -> android.widget.Toast.makeText(app,
                            R.string.settings_gpu_paths_reverted, android.widget.Toast.LENGTH_LONG).show());
                    Kernel.restartPhone(app);
                    runOnUiThread(() -> {
                        if (!isFinishing() && !isDestroyed()) recreate();
                    });
                    return;
                }
                if (boot != Kernel.generation()) return;
                if (!Kernel.ended()) continue;
                Kernel.report(boot, BackgroundService::stop);
                if (owner.get() == null) return;
                String why = Kernel.why(app);
                Kernel.report(boot, () -> {
                    MainActivity a = owner.get();
                    if (a != null) a.panel.showFailure(
                            Device.current(app).words(app.getString(R.string.status_failed)).toString(),
                            why != null ? why : app.getString(R.string.status_failed_detail));
                });
                return;
            }
        }, "boot-watch");
        bootWatch.start();
    }

    private final android.os.Handler volumeHandler = new android.os.Handler(android.os.Looper.getMainLooper());
    private final Runnable volumePoll = new Runnable() {
        @Override
        public void run() {
            panel.sampleFrames();
            if (bootHelp != null && resumed && !isInPictureInPictureMode()) bootHelp.update();
            float v = audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC) / (float) maxVolume;
            boolean landing = android.os.SystemClock.uptimeMillis() - guestAt < 1500;


            if (linkDecided && volumeAtHide < 0 && !landing
                    && (sentVolume < 0 || Math.abs(v - sentVolume) > 0.5f / maxVolume)) {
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
        @Override public void onAudioDevicesAdded(android.media.AudioDeviceInfo[] added) { applyGuestVolume(); }
        @Override public void onAudioDevicesRemoved(android.media.AudioDeviceInfo[] removed) { applyGuestVolume(); }
    };

    @Override
    public void onRequestPermissionsResult(int request, String[] permissions, int[] results) {
        super.onRequestPermissionsResult(request, permissions, results);
        if (request == CameraLink.REQUEST && camera != null)
            camera.permissionResult(results.length != 0 && results[0] == android.content.pm.PackageManager.PERMISSION_GRANTED);
        else if (request == LocationLink.REQUEST && Device.current(this).ios())
            LocationLink.start(this);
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
        sentVolume = v;
        saveSentVolume(v);
        applyGuestVolume();
    }

    private void applyGuestVolume() {
        if (!linkDecided) return;
        float v = guestVolume;
        if (v < 0) return;
        int step = Math.round(v * maxVolume);
        if (step < 0) step = 0;
        if (step > maxVolume) step = maxVolume;
        if (audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC) != step)
            audio.setStreamVolume(android.media.AudioManager.STREAM_MUSIC, step, 0);
    }

    @Override
    protected void onStop() {
        if (mic != null) { mic.focus(false); mic = null; }
        View decor = getWindow().peekDecorView();
        if (decor != null) decor.removeCallbacks(releaseKeysIfUnfocused);
        if (macControls != null) macControls.releaseAllKeys();
        if (motionLink != null) { motionLink.release(); motionLink = null; }
        LocationLink.stop(this);
        if (displayManager != null) displayManager.unregisterDisplayListener(displayListener);
        if (orientationLock != null) orientationLock.stop();
        if (camera != null) camera.pause();
        if (haptics != null) { haptics.close(); haptics = null; }
        volumeHandler.removeCallbacks(volumePoll);
        volumeAtHide = audio.getStreamVolume(android.media.AudioManager.STREAM_MUSIC);
        panel.sampleFrames();
        if (mac || watch) audio.unregisterAudioDeviceCallback(deviceCallback);
        unregisterReceiver(ringerMode);
        if (volume != null) volume.stop();
        if (sound != null) sound.stop();
        link.stop();
        if (homeReady != null) homeReady.stop();
        if (macExternal != null) macExternal.stop();
        link = new PanelLink(panel, this);
        volUpHeld = volDownHeld = chord = iosVolUp = iosVolDown = false;
        panel.setLink(link);
        super.onStop();
    }

    @Override
    protected void onDestroy() {
        if (visible == self) visible = null;
        self.clear();
        if (Kernel.onEnd == end) Kernel.onEnd = null;
        if (camera != null) { camera.close(); camera = null; }
        if (mac && isFinishing()) MacExternalDisplay.setLaunchDisplayId(android.view.Display.DEFAULT_DISPLAY);
        if (end != null && isFinishing() && !isChangingConfigurations()) new Thread(Kernel::shutdown, "ios-close").start();
        super.onDestroy();
    }
}
