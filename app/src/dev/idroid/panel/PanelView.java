// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.app.Activity;
import android.content.Context;
import android.content.SharedPreferences;
import android.database.ContentObserver;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.RectF;
import android.net.Uri;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.os.PowerManager;
import android.os.SystemClock;
import android.provider.Settings;
import android.view.Choreographer;
import android.view.Display;
import android.view.Gravity;
import android.view.HapticFeedbackConstants;
import android.view.InputDevice;
import android.view.MotionEvent;
import android.view.PointerIcon;
import android.view.Surface;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.VelocityTracker;
import android.view.View;
import android.view.ViewConfiguration;
import android.view.Window;
import android.view.WindowManager;
import android.widget.FrameLayout;

import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.util.Collections;
import java.util.concurrent.atomic.AtomicBoolean;

final class PanelView extends SurfaceView implements SurfaceHolder.Callback, PanelLink.Listener, MouseState.Output {
    private volatile int requestedHz;
    private volatile boolean saverOn;
    private final ContentObserver saverObserver = new ContentObserver(new Handler(Looper.getMainLooper())) {
        @Override
        public void onChange(boolean selfChange, Uri uri) {
            boolean saver = saverOnNow();
            if (saver == saverOn) return;
            saverOn = saver;
            applyRate(effectiveHz(saver));
        }
    };
    private final float defaultAspect;
    private final TvRemote remote;
    private int tvHoldStage;
    private int tvPendingReleaseKey;
    private final Runnable tvHold = this::fireTvHold;
    private final Runnable tvTapRelease = this::flushTvTapRelease;
    private final boolean homeView;
    private final boolean watch;
    private final boolean mac;
    private final VisionPointer vision;
    private int visionFinger = -1;
    private boolean visionReading;
    private volatile boolean visionSceneStarted;
    private volatile boolean visionCold;
    private View visionHint;
    private long visionFirstFrame, visionChromeAt;
    private final Runnable visionCheck = this::checkVisionScene;
    private final Runnable visionProbe = this::probeVisionScene;
    private final PenState pen;
    private final boolean penMouse;
    private final boolean pencil;
    private static final float WATCH_FILL = 0.70f;
    static final float WATCH_CORNER = 0.2f;
    private volatile float pixelScale;
    private final SharedPreferences phoneDisplayPrefs;
    private volatile boolean pixelPerfect;
    private volatile boolean aboveNavigationBar;
    private boolean nativeSizeLayout;
    private final SharedPreferences.OnSharedPreferenceChangeListener phoneDisplayChanged = (prefs, key) -> {
        if (key == null || PhoneDisplay.PIXEL_PERFECT.equals(key)) refreshPixelPerfect(prefs);
    };
    private final ZoomButton zoomButton;
    private static final float ZOOM_MOST = 4f, ZOOM_BUTTON_DP = 44f, ZOOM_BUTTON_MARGIN_DP = 14f;
    static final String PAD_ZOOM = "pad_zoom_panel";
    private boolean zoomTakes = true;
    private float zoom = 1f;
    private float zoomX = 0.5f, zoomY = 0.5f;
    private boolean zooming;
    private final TvRemote.ZoomArbitrator tvZoom = new TvRemote.ZoomArbitrator();
    private float zoomFrom, zoomSpan, zoomAtX, zoomAtY;
    private final TvRemote.PhysicalKeys tvPhysicalKeys = new TvRemote.PhysicalKeys();
    private Runnable onLayout;
    private final android.graphics.Path outline = new android.graphics.Path();
    private final android.graphics.Matrix pose = new android.graphics.Matrix(), poseBack = new android.graphics.Matrix();
    private boolean posed, away;
    private volatile boolean hasPoseSource;
    private static final float RIM_MM = 8f, TOP_PULL_MM = 14f;
    private static final long HOLD_MS = 70;
    private final TouchSlots slots = new TouchSlots() {
        @Override void backTouch(int finger, int phase, float u, float v) {
            sendBackTouch(finger, phase, u, v);
        }
        @Override void cancelFinger(long nanos, int finger, float x, float y) {
            if (!rim.cancel(finger))
                link.touch(nanos, finger, PanelLink.CANCEL, x, y, touchMode != MacTouchMode.TOUCHSCREEN);
        }
        @Override void scheduleBackStep(long delayMs) {
            removeCallbacks(this);
            if (delayMs > 0) postDelayed(this, delayMs);
        }
    };
    private final RimTouch rim = new RimTouch() {
        @Override void down(int finger, long nanos, float x, float y) {
            if (slots.active(finger)) send(nanos, finger, PanelLink.DOWN, x, y);
        }
        @Override void delay(boolean start) {
            removeCallbacks(this);
            if (start) postDelayed(this, HOLD_MS);
        }
    };
    private static final float GESTURE_EXCLUSION_HEIGHT_DP = 200f;
    private static final float GESTURE_EXCLUSION_WIDTH_DP = 48f;
    private static final long SPLASH_AFTER_MS = 300, SPLASH_FADE_MS = 500,
            CHIME_AFTER_LOGO_MS = 4000;
    private static final float SPLASH_WIDTH = 0.22f;
    private static final long READY_AT_LATEST_MS = 120_000;
    private static final long WATCH_READY_MS = 45_000;
    private static final long MAC_READY_MS = 12_000;
    private final long readyAtLatest;
    private static final long QUIET_MS = 300, MOVING_MS = 1500, NO_FRAMES_MS = 3000;

    private final Object lock = new Object();
    private int layerEpoch;
    private Bitmap frame;
    private final Matrix frameMatrix = new Matrix();
    private boolean portraitLocked;
    private int quarterTurns;
    private boolean surfaceReady;
    private SurfaceHolder externalHolder;
    private int externalWidth, externalHeight;
    private int surfaceWidth, surfaceHeight;
    private int layoutWidth, layoutHeight;
    private boolean surfaceCleared;
    private int settleFrames;
    private boolean settleRetried;
    private boolean trackpadDrawn;
    private volatile boolean panelOn = true;
    private BootStats stats;
    private final ColorTransform color = new ColorTransform();
    private long linkBaseline;

    void observe(PanelLink source, BootStats boot, boolean fresh) {
        boolean resetOrientation = false;
        synchronized (lock) {
            if (link != source) return;
            if (fresh || stats != boot) {
                bootShown = false;
                if (stats != boot) {
                    splashStart = 0;
                    splashFade = 0;
                    downSince = SystemClock.uptimeMillis();
                }
                linkBaseline = linkFrames;
                ready = false;
                if (vision != null) {
                    removeCallbacks(visionProbe);
                    visionSceneStarted = false;
                    visionCold = fresh;
                }
                post(this::keepMoving);
            }
            if (stats != boot) color.set(null);
            stats = boot;
            linkBaseline = linkFrames;
            if (boot != null && !fresh) {
                boot.resume(android.os.SystemClock.elapsedRealtime(), DisplayLink.frames());
                if (orientationSyncedBoot == boot) orientationSynced = true;
            } else if (fresh) {
                orientationSynced = false;
                orientationSyncedBoot = null;
                orientationResyncPosted = false;
                orientationResyncGen++;
                readyStamp = 0;
                resetOrientation = true;
            }
        }
        if (resetOrientation) removeCallbacks(orientationResync);
        post(() -> {
            synchronized (lock) {
                if (link != source) return;
            }
            if (guestBrightnessBoot == boot) return;
            guestBrightnessBoot = boot;
            guestBrightness = -1;
            if (getContext() instanceof Activity) applyBrightness((Activity) getContext());
        });
    }

    void sampleFrames() {
        Display display = getDisplay();
        int hz = display == null ? 0 : Math.round(display.getRefreshRate());
        synchronized (lock) {
            if (stats != null && stats == Kernel.stats && !stats.ended())
                stats.sample(android.os.SystemClock.elapsedRealtime(), DisplayLink.frames() + linkFrames - linkBaseline,
                        externalHolder == null ? hz : 0);
        }
    }

    private boolean connected;
    private ReadyRedraw readyRedraw;
    private boolean ready;
    private long connectedAt;
    private long readyAt, framesAtReady, framesSeen, lastFrameAt, firstFrameAt;
    private long linkFrames;
    private volatile long laidOutSize;
    private final RectF screen = new RectF();
    private int exclusionWidth, exclusionHeight;
    private int exclusionLeftW, exclusionRightW;
    private boolean exclusionRightEdge;
    private float exclusionDensity;
    private boolean exclusionActive;
    private final AtomicBoolean controlsRefreshQueued = new AtomicBoolean();
    private final Runnable controlsRefresh = () -> {
        controlsRefreshQueued.set(false);
        updateControls();
    };
    private final Paint bitmapPaint = new Paint(Paint.FILTER_BITMAP_FLAG);
    private Bitmap cursorBitmap;
    private byte[] cursorRgba;
    private int cursorImgW, cursorImgH;
    private int cursorX, cursorY, cursorW, cursorH, cursorPanelW, cursorPanelH;
    private boolean cursorVisible;
    private final Paint textPaint = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final SharedPreferences macTouchPrefs;
    private final SharedPreferences.OnSharedPreferenceChangeListener macTouchChanged = (prefs, key) -> {
        if (MacTouchMode.changed(key)) refreshMacTouchMode();
    };
    private final SharedPreferences padZoomPrefs;
    private final SharedPreferences.OnSharedPreferenceChangeListener padZoomChanged = (prefs, key) -> {
        if (key == null || PAD_ZOOM.equals(key)) {
            boolean takes = prefs.getBoolean(PAD_ZOOM, true);
            post(() -> applyZoomTakes(takes));
        }
    };
    private MacTouchMode touchMode;
    private final MacMenuBar menuBar;
    private final MacTouchMouse touchMouse;
    private int stylusPointerId = -1;
    private float stylusX, stylusY;
    private boolean mouseHasLast;
    private final float[] mousePosition = new float[2];
    private float mouseLastX, mouseLastY;
    private int mouseButtons;
    private boolean mouseSplashPress;
    private volatile boolean naturalScroll;
    private static volatile long layerFramesAtBoot;
    private boolean waking;
    private boolean wakingPressed;
    private volatile String status = "", statusDetail = "";
    private volatile boolean failed;
    private final Object drawLock = new Object();
    private PanelLink link;
    private final ExternalTouch externalTouch = new ExternalTouch();
    private final ExternalTouch.Sink externalTouchSink = (nanos, finger, phase, x, y) -> {
        PanelLink target = link;
        if (target != null) target.touch(nanos, finger, phase, x, y, false);
    };
    private float externalTouchX, externalTouchY;

    private final BootAnimation animation = new BootAnimation();
    private boolean bootShown;
    private long downSince = SystemClock.uptimeMillis();
    private long splashStart;
    private long splashFade;
    private boolean orientationSynced;
    private static volatile BootStats orientationSyncedBoot;
    private boolean orientationResyncPosted;
    private int orientationResyncGen;
    private volatile Runnable onOrientationResynced;
    private long readyStamp;
    private final Runnable orientationResync = () -> {
        PanelLink target;
        int gen;
        synchronized (lock) {
            target = link;
            gen = orientationResyncGen;
        }
        syncRotation();
        if (target == null) {
            Runnable told;
            synchronized (lock) {
                if (gen != orientationResyncGen) return;
                orientationResyncPosted = false;
                told = onOrientationResynced;
            }
            if (told != null) told.run();
            return;
        }
        target.resyncOrientation(() -> {
            post(() -> {
                Runnable cur;
                synchronized (lock) {
                    if (link != target || gen != orientationResyncGen) return;
                    orientationResyncPosted = false;
                    cur = onOrientationResynced;
                }
                if (cur != null) cur.run();
            });
        });
    };
    private final Runnable pendingRotationLayout = () -> {
        int w = getWidth(), h = getHeight();
        if (w > 0 && h > 0) {
            layoutScreen(w, h);
            draw();
        }
    };
    private boolean ticking;
    private static final int SETTLE_FRAMES = Build.VERSION.SDK_INT < 34 ? 2 : 1;
    private final Runnable settle = this::settleSurface;

    private final Choreographer.FrameCallback tick = nanos -> {
        ticking = false;
        draw();
        keepMoving();
    };

    PanelView(Context context) {
        super(context);
        Device device = Device.current(context);
        watch = device == Device.WATCH;
        homeView = device == Device.HOMEVIEW;
        mac = device == Device.MAC;
        vision = device == Device.VISION ? new VisionPointer(new VisionPointer.Output() {
            @Override public void send(int phase, float x, float y) {
                PanelLink target = link;
                if (target != null)
                    target.touch(SystemClock.uptimeMillis() * 1_000_000L, 0, phase, x, y, false);
            }
            @Override public void after(long ms, Runnable action) {
                postDelayed(action, ms);
            }
        }) : null;
        pen = new PenState(device == Device.PAD ? PenState.Target.PENCIL
                : device.iphone() || mac ? PenState.Target.MOUSE : PenState.Target.NONE);
        penMouse = pen.mouse();
        pencil = pen.pencil();
        if (Build.VERSION.SDK_INT >= 26) setDefaultFocusHighlightEnabled(false);
        int slop = ViewConfiguration.get(context).getScaledTouchSlop();
        remote = device == Device.TV
                ? new TvRemote(slop, TvRemote.SURFACE_DP * getResources().getDisplayMetrics().density) : null;
        menuBar = mac ? new MacMenuBar(device.home(context), slop, this::sendDirect) : null;
        touchMouse = mac ? new MacTouchMouse(slop, this::sendContacts) : null;
        phoneDisplayPrefs = device.iphone()
                ? context.getSharedPreferences(PhoneDisplay.PREFS, Context.MODE_PRIVATE) : null;
        macTouchPrefs = mac ? context.getSharedPreferences("panel", Context.MODE_PRIVATE) : null;
        padZoomPrefs = device == Device.PAD ? context.getSharedPreferences("panel", Context.MODE_PRIVATE) : null;
        if (mac) {
            setPointerIcon(PointerIcon.getSystemIcon(context, PointerIcon.TYPE_NULL));
            naturalScroll = MacDesktop.effectiveNaturalScroll(MacDesktopPrefs.load(context));
            int[] geom = Device.macPanelGeometry(context);
            defaultAspect = (float) geom[0] / geom[1];
        } else {
            defaultAspect = device.aspect;
        }
        readyAtLatest = watch ? WATCH_READY_MS : mac ? MAC_READY_MS : READY_AT_LATEST_MS;
        saverOn = saverOnNow();
        zoomButton = device == Device.PAD || homeView ? new ZoomButton(context) : null;
        if (device.ios()) setPointerIcon(android.view.PointerIcon.getSystemIcon(context, android.view.PointerIcon.TYPE_NULL));
        if (padZoomPrefs != null)
            zoomTakes = padZoomPrefs.getBoolean(PAD_ZOOM, true);
        if (zoomButton != null && !zoomTakes)
            zoomButton.setContentDescription(context.getString(R.string.pad_zoom_panel));
        getHolder().addCallback(this);
        textPaint.setColor(Color.LTGRAY);
        textPaint.setTextAlign(Paint.Align.CENTER);
        touchMode = currentTouchMode();
    }

    @Override
    protected void onAttachedToWindow() {
        super.onAttachedToWindow();
        if (phoneDisplayPrefs != null) {
            phoneDisplayPrefs.registerOnSharedPreferenceChangeListener(phoneDisplayChanged);
            refreshPixelPerfect(phoneDisplayPrefs);
        }
        if (macTouchPrefs != null) {
            macTouchPrefs.registerOnSharedPreferenceChangeListener(macTouchChanged);
            refreshMacTouchMode();
        }
        if (padZoomPrefs != null)
            padZoomPrefs.registerOnSharedPreferenceChangeListener(padZoomChanged);
        getContext().getContentResolver().registerContentObserver(
                Settings.Global.getUriFor("low_power"), false, saverObserver);
        refreshDesktop();
        if (requestedHz > 0) applyRateNow();
    }

    @Override
    protected void onDetachedFromWindow() {
        removeCallbacks(visionCheck);
        removeCallbacks(visionProbe);
        dismissVisionHint();
        if (remote != null) cancelTvRemote(true);
        cancelContacts(SystemClock.uptimeMillis() * 1000000L, true);
        if (phoneDisplayPrefs != null) {
            phoneDisplayPrefs.unregisterOnSharedPreferenceChangeListener(phoneDisplayChanged);
        }
        if (macTouchPrefs != null) macTouchPrefs.unregisterOnSharedPreferenceChangeListener(macTouchChanged);
        if (padZoomPrefs != null) padZoomPrefs.unregisterOnSharedPreferenceChangeListener(padZoomChanged);
        getContext().getContentResolver().unregisterContentObserver(saverObserver);
        super.onDetachedFromWindow();
    }

    void setStatus(String line, String detail) {
        status = line;
        statusDetail = detail;
        draw();
    }

    void showFailure(String line, String detail) {
        status = line;
        statusDetail = detail;
        failed = true;
        if (vision != null) removeCallbacks(visionProbe);
        draw();
    }

    void clearFailure(boolean reset) {
        if (!reset && !failed) return;
        layerFramesAtBoot = DisplayLink.frames();
        requestedHz = 0;
        failed = false;
        status = "";
        statusDetail = "";
        draw();
    }

    void setLink(PanelLink link) {
        if (vision != null && this.link != link) {
            cancelVisionInput();
            dismissVisionHint();
        }
        if (this.link != link) panelKnown = false;
        if (this.link != link && remote != null) tvPhysicalKeys.clear();
        if (mac && this.link != link) cancelContacts(SystemClock.uptimeMillis() * 1000000L);
        int q;
        synchronized (lock) {
            this.link = link;
            q = quarterTurns;
        }
        if (link != null) link.setDisplayQuarterTurns(q);
        onConnection(link, 0);
    }

    boolean orientationSettled() {
        synchronized (lock) { return quarterTurns == 0 || (orientationSynced && !orientationResyncPosted); }
    }

    void onOrientationResynced(Runnable r) {
        onOrientationResynced = r;
    }

    private void fireTvHold() {
        tvHoldStage = TvRemote.HOLD_NONE;
        if (remote == null || !showsIos()) return;
        flushTvTapRelease();
        int stage = remote.onHoldTimeout(SystemClock.uptimeMillis() * 1_000_000L,
                this::sendTvTouch, this::tvKey);
        if (stage == TvRemote.HOLD_ARM_HOME) {
            performHapticFeedback(HapticFeedbackConstants.KEYBOARD_TAP);
            syncTvHold();
        } else if (stage != TvRemote.HOLD_NONE) {
            performHapticFeedback(HapticFeedbackConstants.LONG_PRESS);
        }
    }

    private void flushTvTapRelease() {
        removeCallbacks(tvTapRelease);
        int key = tvPendingReleaseKey;
        if (key == 0) return;
        tvPendingReleaseKey = 0;
        tvKey(key, false);
    }

    private void syncTvHold() {
        int next = remote != null && showsIos() ? remote.holdStage() : TvRemote.HOLD_NONE;
        if (next == tvHoldStage) return;
        removeCallbacks(tvHold);
        tvHoldStage = next;
        if (next != TvRemote.HOLD_NONE) postDelayed(tvHold, remote.holdDelayMs());
    }

    private void cancelTvRemote(boolean notifyGuest) {
        if (remote == null) return;
        tvZoom.reset();
        removeCallbacks(tvHold);
        tvHoldStage = TvRemote.HOLD_NONE;
        long now = SystemClock.uptimeMillis() * 1_000_000L;
        if (notifyGuest) {
            flushTvTapRelease();
            remote.cancel(now, this::sendTvTouch, this::tvKey);
            tvPhysicalKeys.releaseAll(this::tvKey);
        } else {
            removeCallbacks(tvTapRelease);
            tvPendingReleaseKey = 0;
            remote.cancel(now, null, null);
            tvPhysicalKeys.clear();
        }
    }

    boolean tvPhysicalKey(android.view.KeyEvent e) {
        return remote != null && tvPhysicalKeys.onKey(
                e.getDeviceId(), e.getKeyCode(), e.getAction(), e.getRepeatCount(),
                showsIos(), this::tvKey);
    }

    void tvInputDeviceRemoved(int deviceId) {
        if (remote != null) tvPhysicalKeys.releaseDevice(deviceId, this::tvKey);
    }

    void tvInputFocus(boolean focused) {
        if (remote != null && !focused) tvPhysicalKeys.releaseAll(this::tvKey);
    }

    void tvKey(int key, boolean down) {
        PanelLink target = link;
        if (target == null || remote == null) return;
        if (down) flushTvTapRelease();
        target.hidKey(key >>> 16, key & 0xffff, down);
    }

    void tvPress(int key) {
        PanelLink target = link;
        if (target == null || remote == null) return;
        flushTvTapRelease();
        target.hidKey(key >>> 16, key & 0xffff, true);
        tvPendingReleaseKey = key;
        postDelayed(tvTapRelease, TvRemote.TAP_PRESS_MS);
    }

    void resyncOrientation() {
        post(() -> {
            PanelLink target;
            synchronized (lock) { target = link; }
            if (target != null) target.resyncOrientation();
        });
    }

    void syncRotation() {
        if (watch || mac) return;
        int w = getWidth(), h = getHeight();
        int q = updateQuarterTurns(w, h);
        if (w > 0 && h > 0) {



            layoutScreen(w, h);
            draw();
            boolean expectLandscape = (q == 1 || q == 3);
            if (w != h && (w > h) != expectLandscape) {
                removeCallbacks(pendingRotationLayout);
                post(pendingRotationLayout);
            }
        }
        if (w <= 0 || h <= 0) return;
        layoutScreen(w, h);
        draw();
    }

    void windowModeChanged() {
        if (refreshDesktop()) {
            cancelTouches();
            syncRotation();
        }
    }

    private boolean desktop;

    private boolean refreshDesktop() {
        Context c = getContext();
        boolean now = c instanceof android.app.Activity && DesktopWindow.onDesktop((android.app.Activity) c);
        if (now == desktop) return false;
        desktop = now;
        if (padDesktop()) {
            zooming = false;
            synchronized (lock) {
                zoom = 1f;
                zoomX = zoomY = 0.5f;
            }
            draw();
        }
        refreshControls();
        return true;
    }

    void setPortraitLocked(boolean locked) {
        if (portraitLocked == locked) return;
        cancelTouches();
        portraitLocked = locked;
        syncRotation();
    }

    private int displayQuarterTurns(int width, int height) {
        int q = 0;
        if (!watch && !mac && !homeView && vision == null && remote == null && !portraitLocked) {
            Display d = getDisplay();
            if (desktop && width > 0 && height > 0) return 0;
            int rot = d != null ? d.getRotation() : Surface.ROTATION_0;
            q = rot & 3;
            boolean naturalLandscape = false;
            if (d != null) {
                Display.Mode mode = d.getMode();
                if (mode != null && mode.getPhysicalWidth() > 0 && mode.getPhysicalHeight() > 0) {
                    naturalLandscape = mode.getPhysicalWidth() > mode.getPhysicalHeight();
                } else if (width > 0 && height > 0) {
                    naturalLandscape = (q == Surface.ROTATION_0 || q == Surface.ROTATION_180)
                            ? (width > height)
                            : (height > width);
                }
            }
            if (naturalLandscape) q = (q + 1) & 3;
        }
        return q;
    }

    private int updateQuarterTurns(int width, int height) {
        int q = displayQuarterTurns(width, height);
        PanelLink target;
        synchronized (lock) {
            quarterTurns = q;
            target = link;
        }
        if (target != null) target.setDisplayQuarterTurns(q);
        return q;
    }

    @Override
    protected void onLayout(boolean changed, int left, int top, int right, int bottom) {
        super.onLayout(changed, left, top, right, bottom);
        if (changed && !watch && !mac) syncRotation();
        if (Build.VERSION.SDK_INT >= 29) updateGestureExclusion(right - left, bottom - top);
    }

    @Override
    public android.view.WindowInsets onApplyWindowInsets(android.view.WindowInsets insets) {
        android.view.WindowInsets out = super.onApplyWindowInsets(insets);
        if (Build.VERSION.SDK_INT >= 29) updateGestureExclusion(getWidth(), getHeight());
        return out;
    }

    void refreshGestureExclusion() {
        if (Build.VERSION.SDK_INT >= 29) updateGestureExclusion(getWidth(), getHeight(), true);
    }

    void onDensityChanged() {
        if (zoomButton != null) {
            float d = getResources().getDisplayMetrics().density;
            int size = Math.round(ZOOM_BUTTON_DP * d);
            int margin = Math.round(ZOOM_BUTTON_MARGIN_DP * d);
            android.view.ViewGroup.LayoutParams raw = zoomButton.getLayoutParams();
            if (raw instanceof FrameLayout.LayoutParams) {
                FrameLayout.LayoutParams lp = (FrameLayout.LayoutParams) raw;
                lp.width = size;
                lp.height = size;
                lp.leftMargin = margin;
                lp.bottomMargin = margin;
                zoomButton.setLayoutParams(lp);
            }
            zoomButton.invalidate();
        }
        synchronized (lock) {
            trackpadDrawn = false;
        }
        if (Build.VERSION.SDK_INT >= 29) updateGestureExclusion(getWidth(), getHeight());
        draw();
    }

    private boolean padDesktop() {
        return desktop && zoomButton != null && !homeView;
    }

    private void updateControls() {
        if (zoomButton != null) {
            int visibility = !failed && showsIos() && !padDesktop() ? VISIBLE : INVISIBLE;
            if (zoomButton.getVisibility() != visibility) {
                zoomButton.setVisibility(visibility);
                if (getParent() != null) getParent().requestTransparentRegion(this);
            }
        }
        if (Build.VERSION.SDK_INT >= 29) updateGestureExclusion(getWidth(), getHeight());
    }

    private void refreshControls() {
        if (zoomButton == null && Build.VERSION.SDK_INT < 29) return;
        if (Looper.myLooper() == Looper.getMainLooper()) {
            updateControls();
        } else if (controlsRefreshQueued.compareAndSet(false, true)) {
            post(controlsRefresh);
        }
    }

    @android.annotation.TargetApi(29)
    private void updateGestureExclusion(int width, int height) {
        updateGestureExclusion(width, height, false);
    }

    @android.annotation.TargetApi(29)
    @SuppressWarnings("deprecation")
    private void updateGestureExclusion(int width, int height, boolean force) {
        if (!showsIos()) {
            if (exclusionActive || exclusionWidth != 0) {
                exclusionActive = false;
                exclusionWidth = exclusionHeight = 0;
                exclusionLeftW = exclusionRightW = 0;
                setSystemGestureExclusionRects(Collections.emptyList());
            }
            return;
        }
        if (width <= 0 || height <= 0) return;
        float density = getResources().getDisplayMetrics().density;
        int sysLeft = 0, sysRight = 0;
        android.view.WindowInsets wi = getRootWindowInsets();
        if (wi != null) {
            android.graphics.Insets sg = Build.VERSION.SDK_INT >= 30
                    ? wi.getInsetsIgnoringVisibility(android.view.WindowInsets.Type.systemGestures())
                    : wi.getSystemGestureInsets();
            sysLeft = sg.left;
            sysRight = sg.right;
        }
        int minW = (int) Math.ceil(GESTURE_EXCLUSION_WIDTH_DP * density);
        int leftW = Math.min(width / 2, Math.max(minW, sysLeft));
        int rightW = Math.min(width / 2, Math.max(minW, sysRight));
        int exclH = Math.min(height, (int) (GESTURE_EXCLUSION_HEIGHT_DP * density));
        if (leftW <= 0 || exclH <= 0) return;
        boolean excludeRight = MainActivity.rightEdgeForwardsToIos(getContext());
        if (!force && exclusionActive && width == exclusionWidth && height == exclusionHeight
                && leftW == exclusionLeftW && rightW == exclusionRightW
                && excludeRight == exclusionRightEdge && density == exclusionDensity) return;
        exclusionActive = true;
        exclusionWidth = width;
        exclusionHeight = height;
        exclusionLeftW = leftW;
        exclusionRightW = rightW;
        exclusionRightEdge = excludeRight;
        exclusionDensity = density;
        int exclTop = Math.max(0, Math.min(height - exclH, Math.round(height * 0.55f - exclH / 2f)));
        java.util.ArrayList<Rect> rects = new java.util.ArrayList<>(excludeRight ? 2 : 1);
        rects.add(new Rect(0, exclTop, leftW, exclTop + exclH));
        if (excludeRight && rightW > 0) rects.add(new Rect(width - rightW, exclTop, width, exclTop + exclH));
        setSystemGestureExclusionRects(rects);
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        boolean hasExternal;
        synchronized (lock) {
            surfaceReady = true;
            surfaceCleared = false;
            trackpadDrawn = false;
            splashStart = 0;
            splashFade = 0;
            downSince = SystemClock.uptimeMillis();
            hasExternal = externalHolder != null;
        }
        if (!hasExternal) {
            DisplayLink.surface(this, holder.getSurface());
            color.setGpuBaked(DisplayLink.bakedColor(this));
            color.target(this);
            syncCursorLayer();
            placeLayer();
            applyRateNow();
        }
        draw();
        keepMoving();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (vision != null && (width != surfaceWidth || height != surfaceHeight)) cancelVisionInput();
        boolean hasExternal;
        synchronized (lock) {
            hasExternal = externalHolder != null;
            surfaceCleared = false;
            surfaceWidth = width;
            surfaceHeight = height;
            settleFrames = hasExternal ? 0 : SETTLE_FRAMES;
            settleRetried = false;
            if (hasExternal) trackpadDrawn = false;
        }
        if (!hasExternal) {
            if (!watch && !mac && getWidth() > 0 && getHeight() > 0) layoutScreen(getWidth(), getHeight());
            else layoutScreen(width, height);
        }
        draw();
        removeCallbacks(settle);
        if (!hasExternal) postOnAnimation(settle);
    }

    private void settleSurface() {
        boolean more;
        synchronized (lock) {
            if (!surfaceReady || settleFrames == 0) return;
            more = --settleFrames > 0;
        }
        draw();
        if (!more) {
            synchronized (lock) {
                if (!settleRetried && surfaceReady && externalHolder == null && !watch && !mac
                        && !surfaceCleared && frame == null && !failed && splashStart == 0) {
                    settleRetried = true;
                    settleFrames = 1;
                    more = true;
                }
            }
        }
        if (more) postOnAnimation(settle);
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        endFling();
        if (ticking) {
            ticking = false;
            Choreographer.getInstance().removeFrameCallback(tick);
        }
        boolean hasExternal;
        synchronized (drawLock) {
            synchronized (lock) {
                surfaceReady = false;
                surfaceWidth = surfaceHeight = 0;
                settleFrames = 0;
                surfaceCleared = false;
                trackpadDrawn = false;
                hasExternal = externalHolder != null;
            }
            if (!hasExternal) {
                color.target(null);
                DisplayLink.surface(this, null);
            }
        }
    }

    void setExternalSurface(SurfaceView view, int width, int height) {
        SurfaceHolder holder = view != null ? view.getHolder() : null;
        SurfaceView activeView;
        android.view.Surface activeSurface;
        int layoutW, layoutH;
        boolean targetChanged, routingChanged;
        synchronized (drawLock) {
            synchronized (lock) {
                if (holder == externalHolder && width == externalWidth && height == externalHeight) return;
                targetChanged = holder != externalHolder;
                routingChanged = (holder != null) != (externalHolder != null);
                externalHolder = holder;
                externalWidth = width;
                externalHeight = height;
                surfaceCleared = false;
                if (routingChanged && remote != null) {
                    zoom = 1f;
                    zoomX = zoomY = 0.5f;
                }
                if (holder != null) {
                    trackpadDrawn = false;
                    activeView = view;
                    activeSurface = holder.getSurface();
                    layoutW = width > 0 ? width : getWidth();
                    layoutH = height > 0 ? height : getHeight();
                } else {
                    activeView = this;
                    activeSurface = surfaceReady ? getHolder().getSurface() : null;
                    layoutW = getWidth();
                    layoutH = getHeight();
                }
            }
            if (routingChanged) {
                cancelTouches();
                zooming = false;
                tvZoom.reset();
                touchMode = currentTouchMode();
            }
            if (targetChanged) {
                DisplayLink.surface(this, activeView, activeSurface);
                color.setGpuBaked(activeSurface != null ? DisplayLink.bakedColor(this) : null);
                color.target(activeSurface != null ? activeView : null);
                if (activeSurface != null) syncCursorLayer();
            }
        }
        if (layoutW > 0 && layoutH > 0) layoutScreen(layoutW, layoutH);
        placeLayer();
        if (targetChanged) applyRateNow();
        draw();
        keepMoving();
    }

    private void refreshPixelPerfect(SharedPreferences prefs) {
        boolean enabled = prefs.getBoolean(PhoneDisplay.PIXEL_PERFECT, false);
        if (enabled == pixelPerfect) return;
        cancelTouches();
        pixelPerfect = enabled;
        syncRotation();
    }

    void setAboveNavigationBar(boolean above) {
        if (aboveNavigationBar == above) return;
        aboveNavigationBar = above;
        if (getWidth() > 0 && getHeight() > 0) layoutScreen(getWidth(), getHeight());
    }

    private void layoutScreen(int width, int height) {
        int q = displayQuarterTurns(width, height);
        float aspect = defaultAspect;
        int panelWidth = 0, panelHeight = 0;
        long hostSize = 0;
        synchronized (lock) {
            if (frame != null) {
                aspect = (float) frame.getWidth() / frame.getHeight();
                panelWidth = frame.getWidth();
                panelHeight = frame.getHeight();
            }
        }
        if (panelWidth == 0 && !watch) {
            hostSize = DisplayLink.frameSize();
            int w = (int) (hostSize >>> 32), h = (int) hostSize;
            if (w > 0 && h > 0) {
                aspect = (float) w / h;
                panelWidth = w;
                panelHeight = h;
            } else {
                hostSize = 0;
            }
        }
        boolean rotated = (q & 1) != 0;
        int frameWidth = rotated ? panelHeight : panelWidth;
        int frameHeight = rotated ? panelWidth : panelHeight;
        float displayAspect = rotated && aspect > 0f ? 1f / aspect : aspect;
        float w = Math.min(width, height * displayAspect), h;
        if (watch) {
            w *= getContext() instanceof WatchActivity && ((WatchActivity) getContext()).isInPictureInPictureMode()
                    ? 0.76f : WATCH_FILL;
            if (panelWidth == 0) panelWidth = Device.WATCH.panelWidth;
            if (w >= 2 * panelWidth) w = (float) Math.floor(w / panelWidth) * panelWidth;
        }
        h = w / displayAspect;
        boolean nativeSize = pixelPerfect && frameWidth > 0 && frameHeight > 0
                && frameWidth <= width && frameHeight <= height;
        if (nativeSize) {
            w = frameWidth;
            h = frameHeight;
        } else if (!watch && !mac && vision == null && zoomButton == null
                && (Math.abs(width / displayAspect - height) <= width / 320f
                    || (aboveNavigationBar && PhoneDisplay.navigationSeam(width, height, w)))) {
            w = width;
            h = height;
        }
        laidOutSize = hostSize;
        float left = (width - w) / 2, top = (height - h) / 2;
        int l, t, r, b;
        PanelLink target;
        synchronized (lock) {
            if (visionReading) zoom = width < height ? 2f : 1.5f;
            if (zoom > 1f) {
                w *= zoom;
                h *= zoom;
                left = w <= width ? (width - w) / 2 : Math.max(width - w, Math.min(0, width / 2f - zoomX * w));
                top = h <= height ? (height - h) / 2 : Math.max(height - h, Math.min(0, height / 2f - zoomY * h));
                zoomX = (width / 2f - left) / w;
                zoomY = (height / 2f - top) / h;
            }
            l = Math.round(left);
            t = Math.round(top);
            r = Math.round(left + w);
            b = Math.round(top + h);
            if (w <= width) {
                l = Math.max(0, l);
                r = Math.min(width, r);
            }
            if (h <= height) {
                t = Math.max(0, t);
                b = Math.min(height, b);
            }
            quarterTurns = q;
            target = link;
            screen.set(l, t, r, b);
            layoutWidth = width;
            layoutHeight = height;
            nativeSizeLayout = nativeSize;
            outline.rewind();
            if (watch) outline.addRoundRect(screen, (r - l) * WATCH_CORNER, (r - l) * WATCH_CORNER, android.graphics.Path.Direction.CW);
        }
        if (target != null) target.setDisplayQuarterTurns(q);
        pixelScale = panelWidth > 0 ? (r - l) / (float) panelWidth : 0;
        placeLayer();
        Runnable told = onLayout;
        if (told != null) post(told);
    }

    void pose(android.graphics.Matrix m, boolean away) {
        if (!hasPoseSource) hasPoseSource = true;
        boolean hidden;
        synchronized (lock) {
            boolean was = this.away;
            posed = m != null && m.invert(poseBack);
            if (posed) pose.set(m);
            this.away = away || (m != null && !posed);
            hidden = this.away && !was;
        }
        if (hidden) cancelTouches();
        draw();
    }

    boolean canPose() {
        return DisplayLink.frames() == layerFramesAtBoot;
    }

    private MacTouchMode currentTouchMode() {
        if (!mac) return MacTouchMode.TOUCHSCREEN;
        return externalHolder != null ? MacTouchMode.TRACKPAD : MacTouchMode.get(macTouchPrefs);
    }

    private void refreshMacTouchMode() {
        MacTouchMode mode = currentTouchMode();
        if (mode == touchMode) return;
        cancelContacts(SystemClock.uptimeMillis() * 1000000L);
        touchMode = mode;
    }

    private void cancelContacts(long now) {
        cancelContacts(now, false);
    }

    private void cancelContacts(long now, boolean flushEndingBack) {
        if (vision != null) cancelVisionInput();
        endFling();
        if (menuBar != null) menuBar.cancel();
        if (touchMouse != null) touchMouse.cancel(now);
        if (link == null) {
            slots.reset();
            rim.reset();
            externalTouch.reset();
            return;
        }
        slots.cancelAll(now, flushEndingBack);
        externalTouch.cancelAll(now, externalTouchSink);
        if (stylusPointerId >= 0) {
            link.stylus(now, PanelLink.STYLUS_CANCEL, 0, stylusX, stylusY, 0f, 0f, 0f);
            stylusPointerId = -1;
        }
        if (waking) {
            waking = false;
            refreshControls();
            if (wakingPressed) link.key(PanelLink.USAGE_POWER, false);
            wakingPressed = false;
        }
    }

    void cancelTouches() {
        cancelTouches(false);
    }

    void cancelExternalTouches() {
        if (externalTouch.isEmpty()) return;
        externalTouch.cancelAll(SystemClock.uptimeMillis() * 1000000L, externalTouchSink);
    }

    private void cancelTouches(boolean forZoom) {
        long now = SystemClock.uptimeMillis() * 1000000L;
        if (remote != null) {
            if (forZoom) remote.cancelTouch(now, this::sendTvTouch);
            else cancelTvRemote(true);
        }
        cancelContacts(now);
        if (link == null) return;
        mouseHasLast = false;
        mouseSplashPress = false;
        if (pen.reset() | mouseButtons != 0) {
            mouseButtons = 0;
            link.pointer(now, 0, 0, 0f, 0f);
        }
    }

    static final class PerformanceSnapshot {
        final long linkFrames;
        final boolean connected, panelOn;
        final int requestedHz;

        private PerformanceSnapshot(long linkFrames, boolean connected, boolean panelOn, int requestedHz) {
            this.linkFrames = linkFrames;
            this.connected = connected;
            this.panelOn = panelOn;
            this.requestedHz = requestedHz;
        }
    }

    PerformanceSnapshot performanceSnapshot() {
        synchronized (lock) {
            return new PerformanceSnapshot(linkFrames, connected, panelOn, requestedHz);
        }
    }

    void screen(RectF out) {
        synchronized (lock) { out.set(screen); }
    }

    float pixelScale() {
        return pixelScale;
    }

    void onLayout(Runnable r) {
        onLayout = r;
    }

    private final LockScreen.LockGate lockGate = new LockScreen.LockGate();
    private boolean panelKnown;
    private final Handler sideButtonHandler = new Handler(Looper.getMainLooper());

    void lockGuest() {
        wantGuestLocked(true);
    }

    void wakeGuest() {
        wantGuestLocked(false);
    }

    boolean guestLockPending() {
        return lockGate.pending();
    }

    void cancelGuestLock() {
        lockGate.cancel();
    }

    private void wantGuestLocked(boolean locking) {
        long now = SystemClock.uptimeMillis();
        boolean known, on;
        synchronized (lock) {
            if (watch || mac || zoomButton != null || failed || externalHolder != null) {
                lockGate.cancel();
                return;
            }
            known = panelKnown && link != null
                    && (splashStart == 0 ? up(now) : connected && ready);
            on = panelOn;
        }
        if (lockGate.want(locking, known, on, now)) pressSideButton();
    }

    private void reconcileGuestLock() {
        reconcileGuestLock(true);
    }

    private void reconcileGuestLock(boolean freshReport) {
        synchronized (lock) {
            if (failed || externalHolder != null) {
                lockGate.cancel();
                return;
            }
            boolean runningReport = freshReport && panelKnown
                    && (ready || (!panelOn && lockGate.wantsAwake()));
            if (splashStart != 0 && !runningReport)
                return;
        }
        if (lockGate.reconcile(panelKnown, panelOn, SystemClock.uptimeMillis(), freshReport))
            pressSideButton();
    }

    private void pressSideButton() {
        PanelLink l;
        synchronized (lock) {
            l = link;
        }
        if (l == null) return;
        l.key(PanelLink.USAGE_POWER, true);
        sideButtonHandler.postDelayed(() -> l.key(PanelLink.USAGE_POWER, false),
                LockScreen.SIDE_BUTTON_MS);
        sideButtonHandler.postDelayed(() -> reconcileGuestLock(false),
                LockScreen.SIDE_BUTTON_RETRY_MS + 100);
    }

    private void placeLayer() {
        int l, t, w, h, q;
        float alpha;
        synchronized (lock) {
            float sx = 1, sy = 1;
            if (!watch && !mac && externalHolder == null) {
                sx = PhoneDisplay.surfaceScale(layoutWidth, surfaceWidth);
                sy = PhoneDisplay.surfaceScale(layoutHeight, surfaceHeight);
            }
            l = Math.round(screen.left * sx);
            t = Math.round(screen.top * sy);
            w = Math.round(screen.right * sx) - l;
            h = Math.round(screen.bottom * sy) - t;
            q = quarterTurns;
            alpha = shown(SystemClock.uptimeMillis());
        }
        DisplayLink.alpha(this, failed ? 0 : alpha);
        DisplayLink.panel(this, l, t, w, h, q, panelOn);
    }

    private void draw() {
        synchronized (drawLock) {
            float alpha;
            long now;
            float shown;
            boolean byFrame;
            boolean triggerOrientationResync = false;
            SurfaceHolder target;
            boolean showTrackpad;
            boolean layerOnScreen = DisplayLink.onScreen(this);
            synchronized (lock) {
                target = externalHolder != null ? externalHolder : (surfaceReady ? getHolder() : null);
                if (target == null) return;
                now = SystemClock.uptimeMillis();
                shown = iosShown(now);
                if (layerOnScreen && splashStart == 0) frame = null;
                showTrackpad = externalHolder != null && surfaceReady;
                byFrame = frame == null;
            }
            if (byFrame) layoutByFrameSize();
            boolean needCanvas;
            synchronized (lock) {
                target = externalHolder != null ? externalHolder : (surfaceReady ? getHolder() : null);
                if (target == null) return;
                showTrackpad = externalHolder != null && surfaceReady && !trackpadDrawn;
                boolean empty = !failed && frame == null && splashStart == 0;
                needCanvas = !empty || !surfaceCleared;
                alpha = shown(now);
                if (!failed && alpha > 0f && !orientationSynced) {
                    orientationSynced = true;
                    orientationResyncPosted = true;
                orientationResyncGen++;
                    if (stats != null) orientationSyncedBoot = stats;
                    triggerOrientationResync = true;
                }
            }
            if (needCanvas) {
                Canvas c = null;
                try {
                    c = target.lockHardwareCanvas();
                } catch (IllegalStateException | IllegalArgumentException ignored) {
                }
                if (c != null) {
                    boolean cleared = false;
                    try {
                        synchronized (lock) {
                            c.drawColor(Color.BLACK);
                            c.save();
                            if (!watch && !mac && (layoutWidth != c.getWidth() || layoutHeight != c.getHeight()))
                                c.scale(PhoneDisplay.surfaceScale(layoutWidth, c.getWidth()),
                                        PhoneDisplay.surfaceScale(layoutHeight, c.getHeight()));
                            boolean turned = canPose();
                            if (posed && turned) c.concat(pose);
                            if (away && turned) c.clipRect(0, 0, 0, 0);
                            else if (watch) c.clipPath(outline); else c.clipRect(screen);
                            if (failed) {
                                drawFailure(c);
                            } else {
                                if (frame != null && panelOn && shown > 0) {
                                    if (quarterTurns == 0) {
                                        c.drawBitmap(frame, null, screen, bitmapPaint);
                                    } else {
                                        frameMatrix.reset();
                                        frameMatrix.postTranslate(-frame.getWidth() / 2f, -frame.getHeight() / 2f);
                                        frameMatrix.postRotate(quarterTurns == 1 ? 270f : (quarterTurns == 2 ? 180f : 90f));
                                        float rw = (quarterTurns & 1) != 0 ? frame.getHeight() : frame.getWidth();
                                        float rh = (quarterTurns & 1) != 0 ? frame.getWidth() : frame.getHeight();
                                        frameMatrix.postScale(screen.width() / rw, screen.height() / rh);
                                        frameMatrix.postTranslate(screen.centerX(), screen.centerY());
                                        c.drawBitmap(frame, frameMatrix, bitmapPaint);
                                    }
                                }
                                if (frame != null && panelOn && shown > 0 && canPose() && cursorVisible && cursorBitmap != null
                                        && cursorPanelW > 0 && cursorPanelH > 0 && cursorW > 0 && cursorH > 0) {
                                    float sx = screen.width() / cursorPanelW;
                                    float sy = screen.height() / cursorPanelH;
                                    RectF dst = new RectF(
                                            screen.left + cursorX * sx,
                                            screen.top + cursorY * sy,
                                            screen.left + (cursorX + cursorW) * sx,
                                            screen.top + (cursorY + cursorH) * sy);
                                    float cursorAlpha = shown;
                                    if (cursorAlpha < 1f) {
                                        Paint cp = new Paint(bitmapPaint);
                                        cp.setAlpha((int) (255 * cursorAlpha));
                                        c.drawBitmap(cursorBitmap, null, dst, cp);
                                    } else {
                                        c.drawBitmap(cursorBitmap, null, dst, bitmapPaint);
                                    }
                                }
                                if (splashStart != 0) drawSplash(c, splashTime(now), frame != null ? 1 - shown : 1);
                            }
                            c.restore();
                            cleared = !failed && frame == null && splashStart == 0;
                        }
                    } finally {
                        int width = c.getWidth(), height = c.getHeight();
                        boolean posted = true;
                        try {
                            target.unlockCanvasAndPost(c);
                        } catch (IllegalStateException | IllegalArgumentException ignored) {
                            posted = false;
                        }
                        synchronized (lock) {
                            boolean sized = watch || mac || externalHolder != null
                                    || (width == surfaceWidth && height == surfaceHeight);
                            surfaceCleared = posted && cleared && sized && settleFrames == 0;
                        }
                    }
                }
            }
            if (triggerOrientationResync) {
                removeCallbacks(orientationResync);
                postDelayed(orientationResync, 300);
            }
            if (showTrackpad && drawTrackpad()) {
                synchronized (lock) { trackpadDrawn = true; }
            }
            DisplayLink.alpha(this, failed ? 0 : alpha);
            refreshControls();
        }
    }

    private boolean drawTrackpad() {
        SurfaceHolder phone = getHolder();
        Canvas c = null;
        try {
            c = phone.lockHardwareCanvas();
        } catch (IllegalStateException | IllegalArgumentException ignored) {
            return false;
        }
        if (c == null) return false;
        try {
            int w = c.getWidth(), h = c.getHeight();
            float d = getResources().getDisplayMetrics().density;
            c.drawColor(0xFF0A0A0C);
            float pad = 16f * d, radius = 24f * d;
            RectF box = new RectF(pad, pad, Math.max(pad + 1, w - pad), Math.max(pad + 1, h - pad));
            Paint p = new Paint(Paint.ANTI_ALIAS_FLAG);
            p.setStyle(Paint.Style.FILL);
            p.setColor(0xFF111115);
            c.drawRoundRect(box, radius, radius, p);
            p.setStyle(Paint.Style.STROKE);
            p.setStrokeWidth(Math.max(1f, d));
            p.setColor(0xFF242429);
            c.drawRoundRect(box, radius, radius, p);

            p.setStyle(Paint.Style.FILL);
            p.setTextAlign(Paint.Align.CENTER);
            p.setColor(0xFFAEAEB2);
            p.setTextSize(16f * d);
            c.drawText(getContext().getString(remote != null ? R.string.tv_remote : R.string.settings_mac_trackpad),
                    w / 2f, h * 0.48f, p);
            p.setColor(0xFF6E6E73);
            p.setTextSize(12f * d);
            c.drawText(getContext().getString(remote != null ? R.string.tv_remote_hint : R.string.settings_mac_trackpad_hint),
                    w / 2f, h * 0.48f + 24f * d, p);
            return true;
        } finally {
            try { phone.unlockCanvasAndPost(c); } catch (IllegalStateException | IllegalArgumentException ignored) { }
        }
    }

    View withZoomButton() {
        FrameLayout all = new FrameLayout(getContext());
        all.setMotionEventSplittingEnabled(false);
        all.addView(this);
        float d = getResources().getDisplayMetrics().density;
        int size = Math.round(ZOOM_BUTTON_DP * d);
        FrameLayout.LayoutParams layout = new FrameLayout.LayoutParams(size, size, Gravity.BOTTOM | Gravity.LEFT);
        layout.leftMargin = layout.bottomMargin = Math.round(ZOOM_BUTTON_MARGIN_DP * d);
        all.addView(zoomButton, layout);
        return all;
    }

    private final class ZoomButton extends View {
        private final Paint paint = new Paint(Paint.ANTI_ALIAS_FLAG);

        ZoomButton(Context context) {
            super(context);
            setVisibility(INVISIBLE);
            setContentDescription(context.getString(zoomAction(true)));
            setOnClickListener(v -> setZoomTakes(!zoomTakes));
        }

        @Override
        protected void drawableStateChanged() {
            super.drawableStateChanged();
            invalidate();
        }

        @Override
        protected void onDraw(Canvas c) {
            float d = getResources().getDisplayMetrics().density;
            float x = getWidth() / 2f, y = getHeight() / 2f, r = Math.min(x, y);
            paint.setStyle(Paint.Style.FILL);
            paint.setColor(isPressed() ? 0xCC3A3A3C : 0xAA1C1C1E);
            c.drawCircle(x, y, r, paint);
            paint.setStyle(Paint.Style.STROKE);
            paint.setStrokeWidth(1.8f * d);
            paint.setStrokeCap(Paint.Cap.ROUND);
            paint.setColor(zoomTakes ? 0xFFFFFFFF : 0xFF8E8E93);
            float lens = r * 0.34f, cx = x - r * 0.08f, cy = y - r * 0.08f;
            c.drawCircle(cx, cy, lens, paint);
            float k = 0.7071f;
            c.drawLine(cx + lens * k, cy + lens * k, cx + lens * k + r * 0.3f, cy + lens * k + r * 0.3f, paint);
            c.drawLine(cx - lens * 0.5f, cy, cx + lens * 0.5f, cy, paint);
            if (zoomTakes) c.drawLine(cx, cy - lens * 0.5f, cx, cy + lens * 0.5f, paint);
        }
    }

    private int zoomAction(boolean takes) {
        if (homeView) return takes ? R.string.homeview_zoom_guest : R.string.homeview_zoom_panel;
        return takes ? R.string.pad_zoom_guest : R.string.pad_zoom_panel;
    }

    private void setZoomTakes(boolean takes) {
        if (padZoomPrefs != null) padZoomPrefs.edit().putBoolean(PAD_ZOOM, takes).apply();
        if (padZoomPrefs == null) applyZoomTakes(takes);
    }

    private void applyZoomTakes(boolean takes) {
        if (zoomTakes == takes) return;
        zoomTakes = takes;
        if (!takes) {
            zooming = false;
            tvZoom.reset();
        }
        if (zoomButton != null) {
            zoomButton.setContentDescription(getContext().getString(zoomAction(takes)));
            zoomButton.invalidate();
        }
    }

    private boolean zoomTouch(MotionEvent e) {
        int action = e.getActionMasked();
        if (!zoomTakes) return false;
        if (remote != null) {
            boolean wasTracking = tvZoom.tracking;
            boolean hasTwo = e.getPointerCount() >= 2;
            float x0 = hasTwo ? e.getX(0) : 0f, y0 = hasTwo ? e.getY(0) : 0f;
            float x1 = hasTwo ? e.getX(1) : 0f, y1 = hasTwo ? e.getY(1) : 0f;
            int state = tvZoom.onTouch(action, e.getPointerCount(), x0, y0, x1, y1,
                    timeOf(e), remote, this::sendTvTouch, this::tvKey);
            if (state == TvRemote.ZoomArbitrator.IGNORED) return false;
            if (state == TvRemote.ZoomArbitrator.PENDING) {
                if (!wasTracking) {
                    cancelTouches(true);
                    zoomSpan = tvZoom.downSpan;
                    synchronized (lock) {
                        zoomFrom = zoom;
                        if (!screen.isEmpty()) {
                            zoomAtX = (tvZoom.downMx - screen.left) / Math.max(1f, screen.width());
                            zoomAtY = (tvZoom.downMy - screen.top) / Math.max(1f, screen.height());
                        }
                    }
                }
                return true;
            }
            if (state == TvRemote.ZoomArbitrator.RESET_SPAN) {
                zoomSpan = 0;
                return true;
            }
            if (action != MotionEvent.ACTION_MOVE || e.getPointerCount() != 2) return true;
            syncTvHold();
        } else {
            if (action == MotionEvent.ACTION_DOWN) zooming = false;
            if (!zooming) {
                if (action != MotionEvent.ACTION_POINTER_DOWN || e.getPointerCount() < 2) return false;
                cancelTouches(true);
                zooming = true;
                zoomSpan = 0;
            }
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                zooming = false;
                return true;
            }
            if (action == MotionEvent.ACTION_POINTER_UP || action == MotionEvent.ACTION_POINTER_DOWN) {
                zoomSpan = 0;
                return true;
            }
            if (action != MotionEvent.ACTION_MOVE || e.getPointerCount() < 2) return true;
        }
        float x0 = e.getX(0), y0 = e.getY(0), x1 = e.getX(1), y1 = e.getY(1);
        float span = (float) Math.hypot(x1 - x0, y1 - y0), mx = (x0 + x1) / 2, my = (y0 + y1) / 2;
        int width = getWidth(), height = getHeight();
        boolean reset = false;
        synchronized (lock) {
            if (zoomSpan <= 0 || screen.isEmpty()) {
                zoomSpan = Math.max(1f, span);
                zoomFrom = zoom;
                zoomAtX = (mx - screen.left) / Math.max(1f, screen.width());
                zoomAtY = (my - screen.top) / Math.max(1f, screen.height());
                return true;
            }
            float to = Math.max(1f, Math.min(ZOOM_MOST, zoomFrom * span / zoomSpan));
            float w = screen.width() / zoom * to, h = screen.height() / zoom * to;
            visionReading = false;
            zoom = to;
            zoomX = (width / 2f - (mx - zoomAtX * w)) / w;
            zoomY = (height / 2f - (my - zoomAtY * h)) / h;
            zoomX = w <= width ? 0.5f : Math.max(width / (2f * w), Math.min(1f - width / (2f * w), zoomX));
            zoomY = h <= height ? 0.5f : Math.max(height / (2f * h), Math.min(1f - height / (2f * h), zoomY));
            zoomAtX = (mx - (width / 2f - zoomX * w)) / w;
            zoomAtY = (my - (height / 2f - zoomY * h)) / h;
            if (to <= 1f) {
                zoomX = zoomY = 0.5f;
                reset = true;
            }
        }
        if (reset) cancelTouches(true);
        layoutScreen(width, height);
        draw();
        return true;
    }

    private void drawFailure(Canvas c) {
        textPaint.setAlpha(230);
        textPaint.setTextAlign(Paint.Align.CENTER);
        textPaint.setTextSize(screen.width() * 0.045f);
        c.drawText(status, screen.centerX(), screen.centerY() - screen.width() * 0.03f, textPaint);
        textPaint.setTextSize(screen.width() * 0.03f);
        float room = screen.width() * 0.92f;
        String said = statusDetail;
        android.text.TextPaint line = new android.text.TextPaint(textPaint);
        line.setTextAlign(Paint.Align.LEFT);
        android.text.StaticLayout detail = android.text.StaticLayout.Builder
                .obtain(said, 0, said.length(), line, (int) room)
                .setAlignment(android.text.Layout.Alignment.ALIGN_CENTER)
                .setMaxLines(vision != null ? 5 : 3)
                .setEllipsize(android.text.TextUtils.TruncateAt.END)
                .build();
        c.save();
        c.translate(screen.centerX() - room / 2, screen.centerY());
        detail.draw(c);
        c.restore();
    }

    void layoutByFrameSize() {
        long size = DisplayLink.frameSize();
        if (size == 0 || size == laidOutSize || watch) return;
        int w, h;
        synchronized (lock) {
            w = externalHolder != null && externalWidth > 0 ? externalWidth : getWidth();
            h = externalHolder != null && externalHeight > 0 ? externalHeight : getHeight();
        }
        if (w <= 0 || h <= 0) return;
        layoutScreen(w, h);
    }

    void syncColorTransform() {
        color.setGpuBaked(DisplayLink.bakedColor(this));
    }

    boolean applyWithColor(float[] baked, long nativeCtx) {
        return color.applyGpuBakedAtomic(baked, tx -> DisplayLink.commitNativeTx(nativeCtx, tx));
    }

    void onLayerShown() {
        syncColorTransform();
        if (!DisplayLink.onScreen(this)) return;
        boolean hadFrame;
        synchronized (lock) {
            ++layerEpoch;
            if (link != null) link.releaseFrameBuffer();
            hadFrame = frame != null;
            frame = null;
        }
        if (hadFrame || vision != null) draw();
        keepMoving();
    }

    private void keepMoving() {
        boolean moving;
        synchronized (lock) {
            long now = SystemClock.uptimeMillis();
            boolean up = up(now);
            moving = (surfaceReady || externalHolder != null) && (splashStart != 0 || !up || !bootShown);
        }
        if (moving && !ticking) {
            ticking = true;
            Choreographer.getInstance().postFrameCallback(tick);
        }
    }

    private float splashTime(long now) {
        return Math.min(BootAnimation.INTRO, (now - splashStart) / 1000f);
    }

    private float iosShown(long now) {
        if (!up(now)) {
            splashFade = 0;
            if (stats != null && !bootShown && splashStart == 0 && now - downSince >= SPLASH_AFTER_MS) {
                splashStart = now;
                surfaceCleared = false;
                android.util.Log.i("iDroid", "splash start");
            }
        } else if (splashStart != 0) {
            if (splashFade == 0) splashFade = now;
            if (stats != null && stats.chime()) {
                sideButtonHandler.postDelayed(() -> {
                    if (isAttachedToWindow()) BootChime.play(getContext());
                }, CHIME_AFTER_LOGO_MS);
            }
            if (now - splashFade >= SPLASH_FADE_MS) {
                splashStart = splashFade = 0;
                bootShown = true;
                sideButtonHandler.post(() -> reconcileGuestLock(false));
            }
        }
        if (splashStart == 0 && up(now)) {
            if (vision != null && !bootShown) postDelayed(visionProbe, 2000);
            if (!mac && !watch) bootShown = true;
            if (stats != null) stats.show(); else Kernel.shown();
        }
        return shown(now);
    }

    private boolean homeShown(long now) {
        if (!ready) return true;
        long frames = DisplayLink.frames() + linkFrames;
        if (frames != framesSeen) {
            framesSeen = frames;
            lastFrameAt = now;
            if (firstFrameAt == 0 && frames != framesAtReady) firstFrameAt = now;
        }
        if (firstFrameAt == 0) return now - readyAt >= NO_FRAMES_MS;
        return now - lastFrameAt >= QUIET_MS || now - firstFrameAt >= MOVING_MS;
    }

    private boolean drew() {
        return linkFrames > linkBaseline || stats != null && stats.drew(DisplayLink.frames());
    }

    private boolean visionHasFrame() {
        return DisplayLink.frames() > layerFramesAtBoot || (frame != null && linkFrames > linkBaseline);
    }

    private boolean up(long now) {
        if (vision != null) return connected && visionSceneStarted && visionHasFrame();
        if (mac || remote != null || homeView || WatchActivity.companion) return connected && (drew() || now - connectedAt >= readyAtLatest);
        return drew() && connected || BootWait.panelReady(connected, ready, bootShown, now - connectedAt, readyAtLatest);
    }

    private float shown(long now) {
        if (splashStart == 0) return up(now) ? 1 : 0;
        return splashFade == 0 ? 0 : Math.min(1, (float) (now - splashFade) / SPLASH_FADE_MS);
    }

    private void drawSplash(Canvas c, float t, float opacity) {
        int saved = opacity < 1 ? c.saveLayerAlpha(screen, (int) (255 * opacity)) : c.save();
        c.drawColor(Color.BLACK);
        float scale = Math.min(screen.width(), screen.height());
        float unit = scale * SPLASH_WIDTH / BootAnimation.WIDTH;
        float cy = screen.centerY() - (BootAnimation.TOP + BootAnimation.BOTTOM) / 2 * unit;
        if (t < BootAnimation.INTRO && splashFade == 0) {
            animation.draw(c, screen.centerX(), cy, unit, t);
        } else {
            animation.draw(c, screen.centerX(), cy, unit, BootAnimation.INTRO);
        }
        float told = Math.max(0, Math.min(1, (t - BootAnimation.INTRO + 0.6f) / 0.6f));
        if (told > 0) {
            float y = cy + BootAnimation.BOTTOM * unit + scale * 0.14f;
            textPaint.setAlpha((int) (200 * told));
            textPaint.setTextSize(scale * 0.045f);
            c.drawText(status, screen.centerX(), y, textPaint);
            textPaint.setTextSize(scale * 0.03f);
            float room = screen.width() * 0.92f;
            String said = statusDetail;
            android.text.TextPaint line = new android.text.TextPaint(textPaint);
            line.setTextAlign(Paint.Align.LEFT);
            android.text.StaticLayout detail = android.text.StaticLayout.Builder
                    .obtain(said, 0, said.length(), line, (int) room)
                    .setAlignment(android.text.Layout.Alignment.ALIGN_CENTER)
                    .setMaxLines(vision != null ? 4 : 2)
                    .setEllipsize(android.text.TextUtils.TruncateAt.END)
                    .build();
            c.save();
            c.translate(screen.centerX() - room / 2, y + scale * 0.07f - line.getTextSize());
            detail.draw(c);
            c.restore();
            android.text.TextPaint notePaint = new android.text.TextPaint(textPaint);
            notePaint.setTextAlign(Paint.Align.LEFT);
            notePaint.setAlpha((int) (170 * told));
            notePaint.setTextSize(scale * 0.032f);
            String note = getContext().getString(R.string.boot_lag_note);
            android.text.StaticLayout noteLayout = android.text.StaticLayout.Builder
                    .obtain(note, 0, note.length(), notePaint, (int) room)
                    .setAlignment(android.text.Layout.Alignment.ALIGN_CENTER)
                    .setMaxLines(2)
                    .setEllipsize(android.text.TextUtils.TruncateAt.END)
                    .build();
            c.save();
            c.translate(screen.centerX() - room / 2,
                    y + scale * 0.07f + detail.getHeight() + scale * 0.03f);
            noteLayout.draw(c);
            c.restore();
        }
        c.restoreToCount(saved);
    }

    private boolean skipLinkFrame() {
        if (!DisplayLink.onScreen(this)) return false;
        boolean hadFrame;
        synchronized (lock) {
            hadFrame = frame != null;
            frame = null;
            ++linkFrames;
        }
        if (hadFrame) draw();
        return true;
    }

    @Override
    public boolean onFrame(int width, int height, ByteBuffer pixels) {
        if (skipLinkFrame()) return false;
        boolean resized = false;
        synchronized (drawLock) {
            if (skipLinkFrame()) return false;
            Bitmap next;
            int epoch;
            synchronized (lock) {
                next = frame;
                epoch = layerEpoch;
            }
            if (next == null || next.getWidth() != width || next.getHeight() != height) {
                next = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
                resized = true;
            }
            next.copyPixelsFromBuffer(pixels);
            synchronized (lock) {
                ++linkFrames;
                if (epoch != layerEpoch) return false;
                frame = next;
            }
        }
        if (resized) {
            int lw, lh;
            synchronized (lock) {
                lw = externalHolder != null && externalWidth > 0 ? externalWidth : getWidth();
                lh = externalHolder != null && externalHeight > 0 ? externalHeight : getHeight();
            }
            if (lw > 0 && lh > 0) layoutScreen(lw, lh);
        }
        draw();
        return true;
    }

    private void syncCursorLayer() {
        byte[] rgba;
        int imgW, imgH, x, y, w, h, pw, ph;
        boolean vis;
        synchronized (lock) {
            rgba = cursorRgba;
            imgW = cursorImgW;
            imgH = cursorImgH;
            x = cursorX;
            y = cursorY;
            w = cursorW;
            h = cursorH;
            pw = cursorPanelW;
            ph = cursorPanelH;
            vis = cursorVisible;
        }
        if (rgba != null && imgW > 0 && imgH > 0) {
            DisplayLink.cursorImage(this, imgW, imgH, rgba);
        }
        DisplayLink.cursorPos(this, x, y, w, h, pw, ph, vis);
    }

    @Override
    public void onCursorImage(int width, int height, ByteBuffer pixels) {
        byte[] rgba = java.util.Arrays.copyOf(pixels.array(), width * height * 4);
        boolean cpu;
        synchronized (lock) {
            cursorRgba = rgba;
            cursorImgW = width;
            cursorImgH = height;
            if (cursorBitmap == null || cursorBitmap.getWidth() != width || cursorBitmap.getHeight() != height) {
                cursorBitmap = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
            }
            pixels.rewind();
            cursorBitmap.copyPixelsFromBuffer(pixels);
            cpu = frame != null && canPose();
        }
        DisplayLink.cursorImage(this, width, height, rgba);
        if (cpu) draw();
    }

    @Override
    public void onCursorPos(int x, int y, int w, int h, int panelW, int panelH, boolean visible) {
        boolean cpu;
        synchronized (lock) {
            cursorX = x;
            cursorY = y;
            cursorW = w;
            cursorH = h;
            cursorPanelW = panelW;
            cursorPanelH = panelH;
            cursorVisible = visible;
            cpu = frame != null && canPose();
        }
        DisplayLink.cursorPos(this, x, y, w, h, panelW, panelH, visible);
        if (cpu) draw();
    }

    private int guestBrightness = -1;
    private BootStats guestBrightnessBoot;

    void applyBrightness(Activity a) {
        WindowBrightness.apply(a, guestBrightness);
    }

    @Override
    public void onBrightness(PanelLink source, int percent) {
        post(() -> {
            BootStats boot;
            synchronized (lock) {
                if (link != source) return;
                boot = stats;
            }
            guestBrightnessBoot = boot;
            guestBrightness = percent;
            if (getContext() instanceof Activity) applyBrightness((Activity) getContext());
        });
    }

    @Override
    public void onPower(PanelLink source, boolean on, int hz) {
        synchronized (lock) {
            if (source != link) return;
            panelOn = on;
            if (hz > requestedHz) requestedHz = hz;
        }
        if (hz > 0) applyRateNow();
        placeLayer();
        draw();
        refreshControls();
        post(() -> {
            if (source != link) return;
            panelKnown = true;
            keepScreenOn(panelOn);
            reconcileGuestLock();
        });
    }

    boolean isPanelOn() {
        return panelOn;
    }

    private void keepScreenOn(boolean on) {
        if (!(getContext() instanceof Activity)) return;
        Activity a = (Activity) getContext();
        Window w = a.getWindow();
        if (on && !a.isInPictureInPictureMode()) {
            w.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        } else {
            w.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        }
    }

    private boolean saverOnNow() {
        PowerManager pm = getContext().getSystemService(PowerManager.class);
        return pm != null && pm.isPowerSaveMode();
    }

    private int effectiveHz(boolean saver) {
        if (!saver) return requestedHz;
        int hz = Math.round(Gpu.allowedRate(getContext(), true));
        if (hz < 10) hz = 60;
        return requestedHz > 0 ? Math.min(hz, requestedHz) : hz;
    }

    private void applyRateNow() {
        boolean saver = saverOnNow();
        saverOn = saver;
        applyRate(effectiveHz(saver));
    }

    private void applyRate(int hz) {
        if (hz <= 0) return;
        DisplayLink.frameRate(this, hz);
        post(() -> {
            Display display = getDisplay();
            if (display == null || !(getContext() instanceof Activity)) return;
            Display.Mode now = display.getMode(), best = null;
            for (Display.Mode m : display.getSupportedModes()) {
                if (m.getPhysicalWidth() != now.getPhysicalWidth() || m.getPhysicalHeight() != now.getPhysicalHeight())
                    continue;
                boolean enough = m.getRefreshRate() > hz - 1, bestEnough = best != null && best.getRefreshRate() > hz - 1;
                if (best == null || (enough && !bestEnough)
                        || (enough == bestEnough && (enough ? m.getRefreshRate() < best.getRefreshRate()
                                                            : m.getRefreshRate() > best.getRefreshRate())))
                    best = m;
            }
            if (best == null) return;
            Window window = ((Activity) getContext()).getWindow();
            WindowManager.LayoutParams attrs = window.getAttributes();
            float rate = best.getRefreshRate();
            if (attrs.preferredDisplayModeId == best.getModeId() && attrs.preferredRefreshRate == rate) return;
            attrs.preferredDisplayModeId = best.getModeId();
            attrs.preferredRefreshRate = rate;
            window.setAttributes(attrs);
        });
    }

    private static final class ReadyRedraw extends WeakReference<PanelView> implements Runnable {
        ReadyRedraw(PanelView panel) { super(panel); }

        @Override
        public void run() {
            PanelView panel = get();
            if (panel == null) return;
            synchronized (panel.lock) {
                if (panel.readyRedraw != this) return;
                panel.readyRedraw = null;
            }
            panel.draw();
            panel.keepMoving();
        }
    }

    @Override
    public void onColorMatrix(PanelLink source, float[] matrix) {
        synchronized (lock) {
            if (link != source) return;
            color.set(matrix);
        }
    }

    @Override
    public void onConnection(PanelLink source, int connection) {
        boolean isConnected = connection != 0;
        ReadyRedraw previous, next;
        synchronized (lock) {
            if (link != source) return;
            previous = readyRedraw;
            next = isConnected ? new ReadyRedraw(this) : null;
            readyRedraw = next;
            long now = SystemClock.uptimeMillis();
            boolean wasUp = up(now);
            if (isConnected && stats != null) stats.connection(android.os.SystemClock.elapsedRealtime());
            connected = isConnected;
            connectedAt = now;
            if (!isConnected) cursorVisible = false;
            if (wasUp) downSince = now;
        }
        if (previous != null) removeCallbacks(previous);
        if (isConnected) {
            int q;
            synchronized (lock) { q = quarterTurns; }
            source.setDisplayQuarterTurns(q);
            postDelayed(next, readyAtLatest);
        }
        if (!isConnected) {
            DisplayLink.cursorPos(this, 0, 0, 0, 0, 0, 0, false);
            if (mac) post(() -> {
                synchronized (lock) {
                    if (source != link || connected) return;
                }
                cancelContacts(SystemClock.uptimeMillis() * 1000000L);
            });
        }
        if (Looper.myLooper() == Looper.getMainLooper()) inputConnection(source, connection);
        else post(() -> inputConnection(source, connection));
        draw();
        post(this::keepMoving);
        refreshControls();
    }

    void onReady(boolean isReady, long markerStamp) {
        boolean respringResync = false;
        synchronized (lock) {
            long now = SystemClock.uptimeMillis();
            boolean wasUp = up(now);
            if (isReady && stats != null) stats.home(android.os.SystemClock.elapsedRealtime());
            if (isReady && !ready) {
                readyAt = now;
                framesAtReady = framesSeen = DisplayLink.frames() + linkFrames;
                firstFrameAt = 0;
            } else if (isReady && ready && markerStamp != 0 && markerStamp != readyStamp) {
                respringResync = true;
                orientationResyncPosted = true;
            }
            if (!isReady) {
                orientationSynced = false;
                orientationSyncedBoot = null;
                orientationResyncPosted = false;
                orientationResyncGen++;
                readyStamp = 0;
            } else if (markerStamp != 0) {
                readyStamp = markerStamp;
            }
            ready = isReady;
            if (wasUp && !up(now)) downSince = now;
        }
        if (respringResync) {
            removeCallbacks(orientationResync);
            postDelayed(orientationResync, 600);
        }
        draw();
        post(this::keepMoving);
        refreshControls();
    }

    private void inputConnection(PanelLink source, int connection) {
        if (link != source) return;
        if (connection != 0 && !source.beginInput(connection)) return;
        if (vision != null) {
            cancelVisionInput();
            removeCallbacks(visionCheck);
            removeCallbacks(visionProbe);
            if (connection != 0 && !visionSceneStarted) {
                visionFirstFrame = visionChromeAt = 0;
                post(visionCheck);
            } else if (connection != 0) {
                postDelayed(visionProbe, 2000);
            }
        }
        mouseHasLast = false;
        mouseButtons = 0;
        if (connection == 0) {
            mouseSplashPress = false;
            cancelTvRemote(false);
        }
        stylusPointerId = -1;
        pen.reset();
        slots.reset();
        externalTouch.reset();
        rim.reset();
        waking = false;
        wakingPressed = false;
        if (!watch && !mac && vision == null) {
            mice.connect(connection != 0);
            updateMouseCapture();
        }
    }

    private void probeVisionScene() {
        final BootStats boot;
        final PanelLink source;
        final long since;
        boolean layer = DisplayLink.onScreen(this);
        synchronized (lock) {
            boot = stats;
            source = link;
            since = connectedAt;
            if (!connected || failed || !panelOn || source == null || (!layer && frame == null)
                    || !visionSceneStarted || splashStart != 0 || (!surfaceReady && externalHolder == null)
                    || boot == null || boot != Kernel.stats || !boot.canProbeVisionScene()) return;
        }
        java.io.File home = Device.VISION.home(getContext());
        if (!new java.io.File(home, ".ikernel-shm/vision-launcher").isFile()) {
            if (boot.waitForVisionLauncher(SystemClock.elapsedRealtime())) postDelayed(visionProbe, 5000);
            return;
        }
        if (!boot.beginVisionProbe()) return;
        new Thread(() -> {
            boolean visible = VisionScene.visible(home);
            post(() -> {
                boolean onScreen = DisplayLink.onScreen(this);
                synchronized (lock) {
                    if (!connected || failed || !panelOn || source != link || since != connectedAt
                            || boot != stats || boot != Kernel.stats || splashStart != 0
                            || (!surfaceReady && externalHolder == null) || (!onScreen && frame == null)) return;
                    if (visible) boot.confirmVisionScene();
                    else if (boot.canProbeVisionScene()) postDelayed(visionProbe, 5000);
                }
            });
        }, "vision-scene").start();
    }

    private void checkVisionScene() {
        boolean hasFrame;
        synchronized (lock) {
            if (!connected || failed || visionSceneStarted || link == null) return;
            hasFrame = visionHasFrame();
        }
        if (hasFrame) {
            long now = SystemClock.uptimeMillis();
            if (visionFirstFrame == 0) visionFirstFrame = now;
            java.io.File dir = new java.io.File(Kernel.home(getContext()), ".ikernel-shm");
            java.io.File launcher = new java.io.File(dir, "vision-launcher");
            if (VisionScene.mayUncover(launcher.isFile(), now - visionFirstFrame)) {
                visionSceneStarted = true;
                if (visionCold && visionHint != null) {
                    visionCold = false;
                    visionHint.setVisibility(VISIBLE);
                    postDelayed(visionHideHint, 20000);
                }
                draw();
                keepMoving();
                return;
            }
            if (visionChromeAt == 0 && new java.io.File(dir, "vision-chrome").isFile())
                visionChromeAt = now;
            if (visionChromeAt > 0 && now - visionChromeAt >= 8000 && hasWindowFocus()) {
                visionChromeAt = -1;
                try {
                    if (new java.io.File(dir, "vision-requested").createNewFile() && !launcher.isFile())
                        link.keyPair(PanelLink.PAGE_CONSUMER, PanelLink.USAGE_HOME, true, PanelLink.USAGE_HOME, false);
                } catch (java.io.IOException e) {
                    android.util.Log.w("iDroidPanel", "Cannot record Home request", e);
                }
            }
        }
        postDelayed(visionCheck, 500);
    }

    private final ScrollPacing scroll = new ScrollPacing();
    private VelocityTracker velocity;

    private void endFling() {
        DisplayLink.fling(this, false);
        if (velocity != null) velocity.recycle();
        velocity = null;
    }

    private void trackScroll(MotionEvent e) {
        if (mac || watch || !DisplayLink.LOADED || Build.VERSION.SDK_INT < 31) return;
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            if (velocity != null) velocity.recycle();
            DisplayLink.press(this, !saverOn && hasWindowFocus() ? requestedHz : 0);
            velocity = VelocityTracker.obtain();
            scroll.down(e.getX(), e.getY(), ViewConfiguration.get(getContext()).getScaledTouchSlop());
        } else if (action == MotionEvent.ACTION_CANCEL || action == MotionEvent.ACTION_POINTER_DOWN) {
            endFling();
        }
        if (velocity == null) return;
        velocity.addMovement(e);
        if (action == MotionEvent.ACTION_MOVE) {
            if (scroll.move(e.getX(), e.getY(), e.getEventTime())
                    && !saverOn && requestedHz >= 90 && hasWindowFocus())
                DisplayLink.drag(this, requestedHz);
        } else if (action == MotionEvent.ACTION_UP) {
            ViewConfiguration config = ViewConfiguration.get(getContext());
            velocity.computeCurrentVelocity(1000);
            double speed = Math.hypot(velocity.getXVelocity(), velocity.getYVelocity());
            DisplayLink.fling(this, scroll.fling(e.getX(), e.getY(), e.getEventTime(), speed,
                    config.getScaledMinimumFlingVelocity()));
            velocity.recycle();
            velocity = null;
        }
    }

    static long timeOf(MotionEvent e) {
        return android.os.Build.VERSION.SDK_INT >= 34 ? e.getEventTimeNanos() : e.getEventTime() * 1000000L;
    }

    static long timeOf(MotionEvent e, int h) {
        return android.os.Build.VERSION.SDK_INT >= 34 ? e.getHistoricalEventTimeNanos(h) : e.getHistoricalEventTime(h) * 1000000L;
    }

    private float atRim(float py) {
        if (mac) return py;
        android.util.DisplayMetrics m = getResources().getDisplayMetrics();
        float dpi = m.ydpi >= 100 && m.ydpi <= 1000 ? m.ydpi : m.densityDpi;
        float band = RIM_MM / 25.4f * dpi;
        synchronized (lock) {
            if (nativeSizeLayout) {
                return PhoneDisplay.snapToHostRim(py, getHeight(), screen.top, screen.bottom, band);
            }
            boolean bottomRim = zoomButton == null || screen.bottom >= getHeight() - band;
            boolean topRim = zoomButton == null || screen.top <= band;
            if (bottomRim && py >= screen.bottom - band) return screen.bottom;
            if (topRim && py <= screen.top + band) return screen.top;
            return py;
        }
    }


    private int heldFinger = -1, heldPointer;
    private float heldX, heldY;
    private long heldAt;
    private final Runnable releaseHeld = () -> releaseHeld(false, heldX, heldY, heldAt);

    private float mmToPx(float mm) {
        android.util.DisplayMetrics m = getResources().getDisplayMetrics();
        float dpi = m.ydpi >= 100 && m.ydpi <= 1000 ? m.ydpi : m.densityDpi;
        return mm / 25.4f * dpi;
    }

    private boolean inTopPull(float py) {
        if (mac || watch) return false;
        float band = mmToPx(RIM_MM), pull = mmToPx(TOP_PULL_MM);
        synchronized (lock) {
            boolean topRim = zoomButton == null || screen.top <= band;
            return topRim && py <= screen.top + pull;
        }
    }

    private void releaseHeld(boolean toEdge, float curX, float curY, long now) {
        int f = heldFinger;
        if (f < 0) return;
        heldFinger = -1;
        removeCallbacks(releaseHeld);
        if (!slots.active(f) || link == null) return;
        float y = heldY;
        float top = heldY;
        if (toEdge) synchronized (lock) { y = screen.top; top = screen.top; }
        send(heldAt, f, PanelLink.DOWN, heldX, y);
        if (toEdge && now > heldAt) {
            for (int k = 1; k <= 4; ++k) {
                float frac = k / 4f;
                send(heldAt + Math.round((now - heldAt) * frac), f, PanelLink.MOVE,
                        heldX + (curX - heldX) * frac, top + (curY - top) * frac);
            }
        }
    }

    private boolean stillHeld(MotionEvent e) {
        if (heldFinger < 0) return false;
        int i = e.findPointerIndex(heldPointer);
        if (i < 0) {
            releaseHeld(false, heldX, heldY, heldAt);
            return false;
        }
        float dx = e.getX(i) - heldX, dy = e.getY(i) - heldY;
        float slop = android.view.ViewConfiguration.get(getContext()).getScaledTouchSlop();
        if (dy > slop && dy > Math.abs(dx)) releaseHeld(true, e.getX(i), e.getY(i), timeOf(e));
        else if (dx * dx + dy * dy > slop * slop) releaseHeld(false, e.getX(i), e.getY(i), timeOf(e));
        else return true;
        return false;
    }

    private void send(long nanos, int finger, int phase, float px, float py) {
        float u, v;
        int q;
        synchronized (lock) {
            if (mac && externalHolder != null) {
                int vw = getWidth(), vh = getHeight();
                if (vw <= 0 || vh <= 0) return;
                float panelAspect = screen.width() > 0 && screen.height() > 0
                        ? screen.width() / screen.height() : defaultAspect;
                u = clamp01(ExternalTrackpad.normalizeX(px, vw, vh, panelAspect));
                v = clamp01(ExternalTrackpad.normalizeY(py, vw, vh, panelAspect));
                q = 0;
            } else {
                float sw = screen.width(), sh = screen.height();
                u = sw > 0f ? clamp01((px - screen.left) / sw) : 0.5f;
                v = sh > 0f ? clamp01((py - screen.top) / sh) : 0.5f;
                q = quarterTurns;
            }
        }
        switch (q & 3) {
            case 1:  slots.fingerX[finger] = 1f - v; slots.fingerY[finger] = u;      break;
            case 2:  slots.fingerX[finger] = 1f - u; slots.fingerY[finger] = 1f - v; break;
            case 3:  slots.fingerX[finger] = v;      slots.fingerY[finger] = 1f - u; break;
            default: slots.fingerX[finger] = u;      slots.fingerY[finger] = v;      break;
        }
        link.touch(nanos, finger, phase, slots.fingerX[finger], slots.fingerY[finger], touchMode != MacTouchMode.TOUCHSCREEN);
    }

    boolean backStart(float touchX, float touchY) {
        return backStart(touchX, touchY, false);
    }

    boolean backStart(float touchX, float touchY, boolean fromRight) {
        if (!showsIos()) return false;
        endFling();
        long now = SystemClock.uptimeMillis() * 1000000L;
        reconcileStaleStylus(now, false);
        return slots.backStart(now, panelX(touchX), panelY(touchY), fromRight);
    }

    private void sendBackTouch(int finger, int phase, float u, float v) {
        int q;
        synchronized (lock) { q = quarterTurns; }
        float px, py;
        switch (q & 3) {
            case 1:  px = 1f - v; py = u;      break;
            case 2:  px = 1f - u; py = 1f - v; break;
            case 3:  px = v;      py = 1f - u; break;
            default: px = u;      py = v;      break;
        }
        link.touch(0, finger, phase, px, py, false);
    }

    void backMove(float touchX, float touchY) {
        slots.backMove(panelX(touchX), panelY(touchY));
    }

    boolean homeStart(float touchX, float progress) {
        if (!showsIos()) return false;
        endFling();
        if (!mac && !watch && DisplayLink.LOADED && Build.VERSION.SDK_INT >= 31) {
            DisplayLink.press(this, !saverOn && hasWindowFocus() ? requestedHz : 0);
        }
        long now = SystemClock.uptimeMillis() * 1000000L;
        reconcileStaleStylus(now, false);
        return slots.homeStart(now, homeLift(touchX, progress));
    }

    void homeMove(float touchX, float progress) {
        if (!mac && !watch && DisplayLink.LOADED && Build.VERSION.SDK_INT >= 31
                && !saverOn && requestedHz >= 90 && hasWindowFocus()) {
            DisplayLink.drag(this, requestedHz);
        }
        slots.homeMove(homeLift(touchX, progress));
    }

    private float homeLift(float touchX, float progress) {
        int vw = getWidth(), vh = getHeight();
        float h;
        synchronized (lock) { h = screen.height() > 0f ? screen.height() : vh; }
        return TouchSlots.homeLift(touchX, vw, h, progress);
    }

    void backEnd(boolean commit) {
        slots.backEnd(commit);
    }

    void appSwitcher() {
        if (!showsIos() || !slots.isEmpty()) return;
        endFling();
        final int id = slots.nextSwitcherId();
        final int f = slots.fingerOf(id, true);
        if (f < 0) return;
        slots.fingerX[f] = 0.5f;
        slots.fingerY[f] = 1f;
        link.touch(System.nanoTime(), f, PanelLink.DOWN, slots.fingerX[f], slots.fingerY[f], false);
        for (int i = 1; i <= 28; i++) {
            float remaining = 1f - i / 28f;
            final float y = 0.62f + 0.38f * remaining * remaining;
            postDelayed(() -> {
                if (!slots.matches(f, id)) return;
                slots.fingerY[f] = y;
                link.touch(System.nanoTime(), f, PanelLink.MOVE, slots.fingerX[f], y, false);
            }, i * 16L);
        }
        postDelayed(() -> {
            if (!slots.matches(f, id)) return;
            link.touch(System.nanoTime(), f, PanelLink.UP, slots.fingerX[f], slots.fingerY[f], false);
            slots.release(f);
        }, 28 * 16L + 300);
    }

    void home() {
        if (!showsIos()) return;
        if (vision != null) {
            dismissVisionHint();
            cancelVisionInput();
        }
        if (remote != null) {
            tvPress(TvRemote.HOME);
            return;
        }
        if (!mac && !watch && DisplayLink.LOADED && Build.VERSION.SDK_INT >= 31) {
            DisplayLink.press(this, !saverOn && hasWindowFocus() ? requestedHz : 0);
        }
        link.keyPair(PanelLink.PAGE_CONSUMER, PanelLink.USAGE_HOME, true, PanelLink.USAGE_HOME, false);
    }

    boolean showsIos() {
        if (link == null || !panelOn || waking) return false;
        synchronized (lock) {
            return connected && splashStart == 0 && (vision == null || up(SystemClock.uptimeMillis()));
        }
    }

    private float panelX(float px) {
        synchronized (lock) {
            float w = screen.width();
            return w > 0f ? Math.max(0f, Math.min(1f, (px - screen.left) / w)) : 0.5f;
        }
    }

    private float panelY(float py) {
        synchronized (lock) {
            float h = screen.height();
            return h > 0f ? Math.max(0f, Math.min(1f, (py - screen.top) / h)) : 0.5f;
        }
    }

    static final int EDGE_NONE = 0, EDGE_LEFT = 1, EDGE_RIGHT = 2;
    private static final float BACK_EDGE_DP = 64f;
    private float downX = -1;
    private int takenEdge;

    private void noteEdge(MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) {
            downX = e.getX();
            takenEdge = EDGE_NONE;
        } else if (action == MotionEvent.ACTION_UP) {
            downX = -1;
        } else if (action == MotionEvent.ACTION_CANCEL && downX >= 0) {
            float edge = Math.min(getWidth() / 4f, BACK_EDGE_DP * getResources().getDisplayMetrics().density);
            takenEdge = downX <= edge ? EDGE_LEFT : downX >= getWidth() - edge ? EDGE_RIGHT : EDGE_NONE;
            downX = -1;
        }
    }

    int takenEdge() {
        int edge = takenEdge;
        takenEdge = EDGE_NONE;
        return edge;
    }

    void reloadMacPrefs() {
        if (mac) naturalScroll = MacDesktop.effectiveNaturalScroll(MacDesktopPrefs.load(getContext()));
    }

    static boolean isMouseEvent(MotionEvent e) {
        if (e.isFromSource(InputDevice.SOURCE_MOUSE)
                || e.isFromSource(InputDevice.SOURCE_TOUCHPAD)) return true;
        return e.getPointerCount() > 0 && e.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE;
    }

    private static boolean twoFingerSwipe(MotionEvent e) {
        return Build.VERSION.SDK_INT >= 34
                && e.getClassification() == MotionEvent.CLASSIFICATION_TWO_FINGER_SWIPE;
    }

    private static int mouseButtonMask(MotionEvent e) {
        int s = e.getButtonState();
        int mask = 0;
        if ((s & MotionEvent.BUTTON_PRIMARY) != 0) mask |= 1;
        if ((s & MotionEvent.BUTTON_SECONDARY) != 0) mask |= 2;
        if ((s & MotionEvent.BUTTON_TERTIARY) != 0) mask |= 4;
        if ((s & MotionEvent.BUTTON_BACK) != 0) mask |= 8;
        if ((s & MotionEvent.BUTTON_FORWARD) != 0) mask |= 16;
        return mask;
    }

    boolean handleMouseEvent(MotionEvent e, int viewW, int viewH, boolean fromExternal) {
        if (!mac || link == null || !(isMouseEvent(e) || penMouse(e))) return false;
        int action = e.getActionMasked();
        if (touchMode == MacTouchMode.MOUSE) {
            if (action != MotionEvent.ACTION_HOVER_EXIT) {
                menuBar.cancel();
                if (touchMouse.active()) cancelContacts(timeOf(e));
            }
        } else menuBar.restore();
        synchronized (lock) {
            if (splashStart != 0) {
                if (up(SystemClock.uptimeMillis()) && splashFade == 0 && action == MotionEvent.ACTION_DOWN) {
                    splashFade = SystemClock.uptimeMillis();
                    post(this::keepMoving);
                }
                if (action == MotionEvent.ACTION_DOWN) mouseSplashPress = true;
                else if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) mouseSplashPress = false;
                return true;
            }
        }
        if (mouseSplashPress) {
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                mouseSplashPress = false;
                return true;
            }
            if (action == MotionEvent.ACTION_HOVER_ENTER || action == MotionEvent.ACTION_HOVER_MOVE
                    || action == MotionEvent.ACTION_HOVER_EXIT) {
                mouseSplashPress = false;
            } else if (action != MotionEvent.ACTION_SCROLL) {
                return true;
            }
        }
        if (twoFingerSwipe(e)) {
            if (action == MotionEvent.ACTION_DOWN) {
                mouseHasLast = false;
                updateMousePointer(e, viewW, viewH, fromExternal, mouseButtons);
                return true;
            }
            if (action == MotionEvent.ACTION_MOVE) {
                float dy = 0f, dx = 0f;
                for (int h = 0; h < e.getHistorySize(); h++) {
                    dy = TouchpadScroll.add(dy,
                            e.getHistoricalAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE, h));
                    dx = TouchpadScroll.add(dx,
                            e.getHistoricalAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_X_DISTANCE, h));
                }
                dy = TouchpadScroll.add(dy, e.getAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_Y_DISTANCE));
                dx = TouchpadScroll.add(dx, e.getAxisValue(MotionEvent.AXIS_GESTURE_SCROLL_X_DISTANCE));
                if (dy != 0f || dx != 0f) link.wheel(TouchpadScroll.wheel(dy), TouchpadScroll.wheel(dx));
                return true;
            }
            if (action == MotionEvent.ACTION_UP) return true;
        }
        if (action == MotionEvent.ACTION_SCROLL) {
            float vy = e.getAxisValue(MotionEvent.AXIS_VSCROLL);
            float hx = e.getAxisValue(MotionEvent.AXIS_HSCROLL);
            if (vy != 0f || hx != 0f) {
                if (e.isFromSource(InputDevice.SOURCE_MOUSE)
                        && e.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE) {
                    mouseHasLast = false;
                    updateMousePointer(e, viewW, viewH, fromExternal, mouseButtons);
                }
                float sign = naturalScroll ? 1f : -1f;
                link.wheel(vy * 3.0f * sign, -hx * 3.0f * sign);
            }
            return true;
        }
        if (action == MotionEvent.ACTION_HOVER_EXIT) {
            mouseHasLast = false;
            return true;
        }
        if (action == MotionEvent.ACTION_CANCEL) {
            mouseHasLast = false;
            if (penMouse(e)) penButtons(e);
            if (mouseButtons != 0) {
                mouseButtons = 0;
                link.pointer(timeOf(e), 0, 0, 0f, 0f);
            }
            return true;
        }
        if (penMouse(e)) penButtonClick(e, action == MotionEvent.ACTION_DOWN || action == MotionEvent.ACTION_MOVE);
        updateMousePointer(e, viewW, viewH, fromExternal, penMouse(e) ? penButtons(e) : mouseButtonMask(e));
        return true;
    }

    private boolean penMouse(MotionEvent e) {
        return penMouse && e.getPointerCount() > 0 && isStylus(e, 0);
    }

    private static boolean penButton(MotionEvent e) {
        return (e.getButtonState() & (MotionEvent.BUTTON_STYLUS_PRIMARY | MotionEvent.BUTTON_STYLUS_SECONDARY)) != 0;
    }

    private int penButtons(MotionEvent e) {
        int id = e.getPointerId(0);
        PenState.Tip tip;
        switch (e.getActionMasked()) {
            case MotionEvent.ACTION_DOWN: tip = PenState.Tip.DOWN; break;
            case MotionEvent.ACTION_MOVE: tip = PenState.Tip.MOVE; break;
            case MotionEvent.ACTION_UP: tip = PenState.Tip.UP; break;
            case MotionEvent.ACTION_CANCEL: tip = PenState.Tip.CANCEL; break;
            case MotionEvent.ACTION_POINTER_DOWN: tip = PenState.Tip.OTHER_DOWN; break;
            case MotionEvent.ACTION_POINTER_UP:
                tip = e.getActionIndex() == 0 ? PenState.Tip.UP : PenState.Tip.OTHER_UP;
                break;
            default: return 0;
        }
        return pen.tip(tip, id, penButton(e));
    }

    private void penPointer(MotionEvent e, int i, int buttons) {
        float px = e.getX(i), py = e.getY(i);
        if (!Float.isFinite(px) || !Float.isFinite(py)) return;
        float u, v;
        int q;
        synchronized (lock) {
            float sw = screen.width(), sh = screen.height();
            if (sw <= 0f || sh <= 0f) return;
            u = clamp01((px - screen.left) / sw);
            v = clamp01((py - screen.top) / sh);
            q = quarterTurns & 3;
        }
        float x, y;
        switch (q) {
            case 1:  x = 1f - v; y = u;      break;
            case 2:  x = 1f - u; y = 1f - v; break;
            case 3:  x = v;      y = 1f - u; break;
            default: x = u;      y = v;      break;
        }
        link.pointer(timeOf(e), buttons, PanelLink.POINTER_ABSOLUTE, x, y);
    }

    private void updateMousePointer(MotionEvent e, int viewW, int viewH, boolean fromExternal, int buttons) {
        if (buttons != 0 && buttons == mouseButtons && e.getActionMasked() == MotionEvent.ACTION_MOVE
                && e.getToolType(0) == MotionEvent.TOOL_TYPE_MOUSE) {
            for (int h = 0; h < e.getHistorySize(); ++h)
                mouseSample(timeOf(e, h), e.getHistoricalX(0, h), e.getHistoricalY(0, h),
                        viewW, viewH, fromExternal, buttons);
        }
        mouseSample(timeOf(e), e.getX(), e.getY(), viewW, viewH, fromExternal, buttons);
    }

    private void mouseSample(long time, float x, float y, int viewW, int viewH, boolean fromExternal, int buttons) {
        if (!Float.isFinite(x) || !Float.isFinite(y)) return;
        float nx, ny;
        synchronized (lock) {
            if (!ExternalTrackpad.normalizeMouse(x, y, viewW, viewH,
                    externalHolder != null, fromExternal,
                    screen.left, screen.top, screen.width(), screen.height(), mousePosition)) return;
            nx = mousePosition[0];
            ny = mousePosition[1];
        }
        if (!mouseHasLast || nx != mouseLastX || ny != mouseLastY || buttons != mouseButtons) {
            mouseLastX = nx;
            mouseLastY = ny;
            mouseHasLast = true;
            mouseButtons = buttons;
            link.pointer(time, buttons, PanelLink.POINTER_ABSOLUTE, nx, ny);
        }
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent e) {
        if (vision != null && (isMouseEvent(e) || e.getActionMasked() == MotionEvent.ACTION_SCROLL))
            return visionEvent(e);
        if (!watch && !mac && Mouse.motion(e)) return mouseEvent(e, false);
        int action = e.getActionMasked();
        if ((pencil || penMouse) && e.getPointerCount() > 0 && isStylus(e, 0)
                && (action == MotionEvent.ACTION_BUTTON_PRESS || action == MotionEvent.ACTION_BUTTON_RELEASE)) {
            penButtonClick(e, false);
            return true;
        }
        if (action == MotionEvent.ACTION_SCROLL
                || action == MotionEvent.ACTION_HOVER_ENTER
                || action == MotionEvent.ACTION_HOVER_MOVE
                || action == MotionEvent.ACTION_HOVER_EXIT
                || action == MotionEvent.ACTION_BUTTON_PRESS
                || action == MotionEvent.ACTION_BUTTON_RELEASE) {
            if (handleMouseEvent(e, getWidth(), getHeight(), false)) return true;
        }
        return super.onGenericMotionEvent(e);
    }

    private static boolean isStylus(MotionEvent e, int pointerIndex) {
        int tt = e.getToolType(pointerIndex);
        return tt == MotionEvent.TOOL_TYPE_STYLUS || tt == MotionEvent.TOOL_TYPE_ERASER;
    }

    private static float clamp01(float v) {
        return v < 0f ? 0f : (v > 1f ? 1f : v);
    }

    private void sendStylusSample(long nanos, int phase, boolean inRange, boolean touching,
                                  MotionEvent e, int i, int historyIndex) {
        float px = historyIndex < 0 ? e.getX(i) : e.getHistoricalX(i, historyIndex);
        float py = historyIndex < 0 ? e.getY(i) : e.getHistoricalY(i, historyIndex);
        float pressure = historyIndex < 0 ? e.getPressure(i) : e.getHistoricalPressure(i, historyIndex);
        float tiltRad = historyIndex < 0
                ? e.getAxisValue(MotionEvent.AXIS_TILT, i)
                : e.getHistoricalAxisValue(MotionEvent.AXIS_TILT, i, historyIndex);
        float orientRad = historyIndex < 0
                ? e.getAxisValue(MotionEvent.AXIS_ORIENTATION, i)
                : e.getHistoricalAxisValue(MotionEvent.AXIS_ORIENTATION, i, historyIndex);
        float u, v;
        int q;
        synchronized (lock) {
            float sw = screen.width(), sh = screen.height();
            u = sw > 0f ? clamp01((px - screen.left) / sw) : 0.5f;
            v = sh > 0f ? clamp01((py - screen.top) / sh) : 0.5f;
            q = quarterTurns & 3;
        }
        float x, y;
        switch (q) {
            case 1:  x = 1f - v; y = u;      break;
            case 2:  x = 1f - u; y = 1f - v; break;
            case 3:  x = v;      y = 1f - u; break;
            default: x = u;      y = v;      break;
        }
        float clampedPressure = clamp01(pressure);
        float halfPi = (float) (Math.PI * 0.5);
        float twoPi = (float) (Math.PI * 2.0);
        float tiltFromVerticalRad = Math.max(0f, Math.min(halfPi, tiltRad));
        float azimuthRad = ((orientRad + (1 + q) * halfPi) % twoPi + twoPi) % twoPi;
        int flags = 0;
        if (inRange) flags |= PanelLink.STYLUS_FLAG_IN_RANGE;
        if (touching) {
            flags |= PanelLink.STYLUS_FLAG_TOUCH;
            stylusX = x;
            stylusY = y;
            pen.noteTipContact();
        }
        if (e.getToolType(i) == MotionEvent.TOOL_TYPE_ERASER) flags |= PanelLink.STYLUS_FLAG_ERASER;
        penButtonClick(e, touching);
        link.stylus(nanos, phase, flags, x, y, clampedPressure, tiltFromVerticalRad, azimuthRad);
    }

    private void penButtonClick(MotionEvent e, boolean touching) {
        if (link != null && pen.button(e.getEventTime(), penButton(e), touching)) penClicked(e);
    }

    void triggerPencilDoubleTap(long sampleTimeNs) {
        if (!pencil || link == null || !showsIos() || stylusPointerId >= 0) return;
        if (!pen.allowTap(android.os.SystemClock.uptimeMillis())) return;
        link.stylus(sampleTimeNs, PanelLink.STYLUS_PENCIL_TAP, 0, stylusX, stylusY, 0f, 0f, 0f);
    }

    void onOplusStylusClick(boolean doubleClick, String actionExtra) {
        if (!pencil || link == null || !showsIos()) return;
        long nowMs = android.os.SystemClock.uptimeMillis();
        if (pen.broadcastClick(nowMs, doubleClick, actionExtra, stylusPointerId >= 0)) {
            triggerPencilDoubleTap(nowMs * 1_000_000L);
        }
    }

    private void penClicked(MotionEvent e) {
        switch (pen.click()) {
            case PENCIL_TAP:
                triggerPencilDoubleTap(timeOf(e));
                break;
            case RIGHT_CLICK:
                if (mac) {
                    updateMousePointer(e, getWidth(), getHeight(), false, PenState.RIGHT);
                    updateMousePointer(e, getWidth(), getHeight(), false, 0);
                } else {
                    penPointer(e, 0, PenState.RIGHT);
                    penPointer(e, 0, 0);
                }
                break;
            default:
                break;
        }
    }

    boolean stylusButtonKey(android.view.KeyEvent e) {
        if (!pencil) return false;
        int code = e.getKeyCode();
        if (code != android.view.KeyEvent.KEYCODE_STYLUS_BUTTON_PRIMARY
                && code != android.view.KeyEvent.KEYCODE_STYLUS_BUTTON_SECONDARY
                && code != android.view.KeyEvent.KEYCODE_STYLUS_BUTTON_TERTIARY
                && code != android.view.KeyEvent.KEYCODE_STYLUS_BUTTON_TAIL) {
            return false;
        }
        int action = e.getAction();
        boolean touching = stylusPointerId >= 0;
        if (action == android.view.KeyEvent.ACTION_DOWN) {
            if (e.getRepeatCount() == 0) pen.keyButton(e.getEventTime(), true, touching);
            return true;
        }
        if (action == android.view.KeyEvent.ACTION_UP) {
            if (e.isCanceled()) {
                pen.cancelKeyButton();
            } else if (pen.keyButton(e.getEventTime(), false, touching)) {
                triggerPencilDoubleTap(e.getEventTime() * 1_000_000L);
            }
            return true;
        }
        return true;
    }

    @Override
    public boolean onHoverEvent(MotionEvent e) {
        if (vision != null) return visionEvent(e);
        if (link == null || mac || !showsIos()) return super.onHoverEvent(e);
        if (e.getPointerCount() <= 0 || !isStylus(e, 0)) return super.onHoverEvent(e);
        android.graphics.Matrix back = null;
        if (hasPoseSource && canPose()) {
            synchronized (lock) {
                if (away) return true;
                if (posed) back = new android.graphics.Matrix(poseBack);
            }
        }
        MotionEvent on = back == null ? e : MotionEvent.obtain(e);
        if (back != null) on.transform(back);
        try {
            if (penMouse) {
                penAsMouse(on);
                penButtonClick(on, false);
                int action = on.getActionMasked();
                if (action == MotionEvent.ACTION_HOVER_ENTER || action == MotionEvent.ACTION_HOVER_MOVE)
                    penPointer(on, 0, 0);
                return true;
            }
            switch (on.getActionMasked()) {
                case MotionEvent.ACTION_HOVER_ENTER:
                    sendStylusSample(timeOf(on), PanelLink.STYLUS_HOVER_ENTER, true, false, on, 0, -1);
                    return true;
                case MotionEvent.ACTION_HOVER_MOVE:
                    for (int h = 0; h < on.getHistorySize(); ++h) {
                        sendStylusSample(timeOf(on, h), PanelLink.STYLUS_HOVER_MOVE, true, false, on, 0, h);
                    }
                    sendStylusSample(timeOf(on), PanelLink.STYLUS_HOVER_MOVE, true, false, on, 0, -1);
                    return true;
                case MotionEvent.ACTION_HOVER_EXIT:
                    sendStylusSample(timeOf(on), PanelLink.STYLUS_HOVER_EXIT, false, false, on, 0, -1);
                    return true;
                default:
                    return super.onHoverEvent(e);
            }
        } finally {
            if (on != e) on.recycle();
        }
    }

    private void sendTvTouch(long timeNs, int phase, float x, float y) {
        if (!showsIos()) return;
        PanelLink target = link;
        if (target != null) target.touch(timeNs, 0, phase, x, y, false);
    }

    private final Runnable visionHideHint = this::dismissVisionHint;

    void visionHint(View hint) {
        visionHint = hint;
    }

    private void dismissVisionHint() {
        if (visionHint == null) return;
        removeCallbacks(visionHideHint);
        visionHint.setVisibility(GONE);
    }

    void toggleVisionZoom() {
        if (vision == null || getWidth() == 0 || getHeight() == 0) return;
        dismissVisionHint();
        cancelVisionInput();
        zooming = false;
        synchronized (lock) {
            visionReading = zoom <= 1f;
            zoom = 1f;
            zoomX = zoomY = 0.5f;
        }
        layoutScreen(getWidth(), getHeight());
        draw();
    }

    private void cancelVisionInput() {
        visionFinger = -1;
        vision.cancel();
    }

    private boolean visionEvent(MotionEvent e) {
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_CANCEL || !showsIos()) {
            cancelVisionInput();
            return true;
        }
        if (e.getPointerCount() == 0 || action == MotionEvent.ACTION_POINTER_DOWN) return true;
        int index = action == MotionEvent.ACTION_MOVE ? e.findPointerIndex(visionFinger) : e.getActionIndex();
        if (index < 0 || index >= e.getPointerCount()) return true;
        int id = e.getPointerId(index);
        float px = e.getX(index), py = e.getY(index);
        float x, y;
        boolean inside;
        synchronized (lock) {
            if (screen.isEmpty()) return true;
            inside = screen.contains(px, py);
            x = (px - screen.left) / screen.width();
            y = (py - screen.top) / screen.height();
        }
        if (!Float.isFinite(x) || !Float.isFinite(y)) return true;
        switch (action) {
            case MotionEvent.ACTION_HOVER_ENTER:
            case MotionEvent.ACTION_HOVER_MOVE:
                if (inside && visionFinger < 0) vision.hover(x, y);
                break;
            case MotionEvent.ACTION_SCROLL:
                if (inside && visionFinger < 0) {
                    dismissVisionHint();
                    vision.wheel(x, y, e.getAxisValue(MotionEvent.AXIS_VSCROLL));
                }
                break;
            case MotionEvent.ACTION_BUTTON_PRESS:
            case MotionEvent.ACTION_DOWN:
                if (action == MotionEvent.ACTION_BUTTON_PRESS && e.getActionButton() != MotionEvent.BUTTON_PRIMARY)
                    return true;
                if (isMouseEvent(e) && (e.getButtonState() & MotionEvent.BUTTON_SECONDARY) != 0) return true;
                if (!inside || visionFinger >= 0) return true;
                dismissVisionHint();
                visionFinger = id;
                vision.down(x, y);
                break;
            case MotionEvent.ACTION_MOVE:
                if (id == visionFinger) vision.move(x, y);
                break;
            case MotionEvent.ACTION_BUTTON_RELEASE:
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP:
                if (action == MotionEvent.ACTION_BUTTON_RELEASE && e.getActionButton() != MotionEvent.BUTTON_PRIMARY)
                    return true;
                if (id == visionFinger) {
                    visionFinger = -1;
                    vision.up(x, y);
                }
                break;
            default:
                break;
        }
        return true;
    }

    static boolean isExternalTouchscreen(MotionEvent e) {
        if (e == null || !e.isFromSource(android.view.InputDevice.SOURCE_TOUCHSCREEN) || isMouseEvent(e)) return false;
        android.view.InputDevice device = e.getDevice();
        return device != null && Build.VERSION.SDK_INT >= 29 && device.isExternal();
    }

    boolean handleExternalTouch(MotionEvent e, int viewW, int viewH, boolean fromExternal) {
        if (!mac || e == null || viewW <= 0 || viewH <= 0) return false;
        if (!e.isFromSource(android.view.InputDevice.SOURCE_TOUCHSCREEN) || isMouseEvent(e)) return false;
        if (!fromExternal) {
            boolean elsewhere;
            synchronized (lock) { elsewhere = externalHolder != null; }
            if (!elsewhere || !isExternalTouchscreen(e)) return false;
        }
        if (link == null) return true;
        int action = e.getActionMasked();
        if (action == MotionEvent.ACTION_DOWN) requestUnbufferedDispatch(e);
        if (handlePowerTouch(e)) return true;
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                int i = e.getActionIndex();
                externalPoint(e, i, -1, fromExternal, viewW, viewH);
                if (action == MotionEvent.ACTION_DOWN) {
                    externalTouch.primaryDown(timeOf(e), e.getPointerId(i), externalTouchX, externalTouchY,
                            externalTouchSink);
                } else {
                    externalTouch.down(timeOf(e), e.getPointerId(i), externalTouchX, externalTouchY,
                            externalTouchSink);
                }
                break;
            }
            case MotionEvent.ACTION_MOVE:
                for (int h = 0; h <= e.getHistorySize(); ++h) {
                    boolean last = h == e.getHistorySize();
                    long at = last ? timeOf(e) : timeOf(e, h);
                    for (int i = 0; i < e.getPointerCount(); ++i) {
                        externalPoint(e, i, last ? -1 : h, fromExternal, viewW, viewH);
                        externalTouch.move(at, e.getPointerId(i), externalTouchX, externalTouchY,
                                externalTouchSink);
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                int i = e.getActionIndex();
                externalPoint(e, i, -1, fromExternal, viewW, viewH);
                externalTouch.up(timeOf(e), e.getPointerId(i), externalTouchX, externalTouchY,
                        (e.getFlags() & MotionEvent.FLAG_CANCELED) != 0, externalTouchSink);
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                externalTouch.cancelAll(timeOf(e), externalTouchSink);
                break;
            default:
                break;
        }
        return true;
    }

    private void externalPoint(MotionEvent e, int pointer, int history, boolean fromExternal,
                               int viewW, int viewH) {
        float px = history < 0 ? e.getX(pointer) : e.getHistoricalX(pointer, history);
        float py = history < 0 ? e.getY(pointer) : e.getHistoricalY(pointer, history);
        synchronized (lock) {
            if (fromExternal && screen.width() > 0 && screen.height() > 0) {
                externalTouchX = (px - screen.left) / screen.width();
                externalTouchY = (py - screen.top) / screen.height();
            } else {
                externalTouchX = px / viewW;
                externalTouchY = py / viewH;
            }
        }
    }
    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (vision != null) {
            if (!isMouseEvent(e)) {
                if (showsIos() && zoomTouch(e)) return true;
            }
            return visionEvent(e);
        }
        if (remote != null) {
            int action = e.getActionMasked();
            synchronized (lock) {
                if (splashStart != 0) {
                    if (up(SystemClock.uptimeMillis()) && splashFade == 0 && action == MotionEvent.ACTION_DOWN) {
                        splashFade = SystemClock.uptimeMillis();
                        post(this::keepMoving);
                    }
                    return true;
                }
            }
            if (action == MotionEvent.ACTION_DOWN && !panelOn) {
                waking = true;
                refreshControls();
                wakingPressed = link != null && !lockGate.wantsAwake();
                if (wakingPressed) link.key(PanelLink.USAGE_POWER, true);
            }
            if (waking) {
                if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                    waking = false;
                    refreshControls();
                    if (wakingPressed && link != null) link.key(PanelLink.USAGE_POWER, false);
                    wakingPressed = false;
                }
                return true;
            }
            if (action == MotionEvent.ACTION_DOWN) {
                requestUnbufferedDispatch(e);
                flushTvTapRelease();
            }
            int idx = (action == MotionEvent.ACTION_POINTER_DOWN || action == MotionEvent.ACTION_POINTER_UP)
                    ? e.getActionIndex() : 0;
            int ptrCount = e.getPointerCount();
            if (action == MotionEvent.ACTION_MOVE) {
                if (ptrCount == 1) {
                    int pid0 = e.getPointerId(0);
                    for (int h = 0, n = e.getHistorySize(); h < n; h++) {
                        remote.touch(MotionEvent.ACTION_MOVE, timeOf(e, h), pid0, 1,
                                e.getHistoricalX(0, h), e.getHistoricalY(0, h),
                                e.getHistoricalEventTime(h) - e.getDownTime(),
                                ViewConfiguration.getLongPressTimeout(), this::sendTvTouch, this::tvKey);
                    }
                } else {
                    for (int p = 0; p < ptrCount; p++) {
                        remote.trackPointer(e.getPointerId(p), e.getX(p), e.getY(p));
                    }
                }
            }
            int key = remote.touch(action, timeOf(e), e.getPointerId(idx), ptrCount,
                    e.getX(idx), e.getY(idx),
                    e.getEventTime() - e.getDownTime(), ViewConfiguration.getLongPressTimeout(),
                    this::sendTvTouch, this::tvKey);
            syncTvHold();
            boolean elsewhere;
            synchronized (lock) { elsewhere = externalHolder != null; }
            if (!elsewhere) {
                if (remote.isHoldingKey()) {
                    tvZoom.reset();
                } else {
                    zoomTouch(e);
                }
            }
            if (key != 0 && showsIos()) tvPress(key);
            return true;
        }
        if (mac && handleExternalTouch(e, getWidth(), getHeight(), false)) return true;
        if (!watch && !mac && Mouse.motion(e)) return mouseEvent(e, false);
        if (penMouse && !mac && e.getPointerCount() > 0 && isStylus(e, 0)) {
            penAsMouse(e);
            int pa = e.getActionMasked();
            penButtonClick(e, pa == MotionEvent.ACTION_DOWN || pa == MotionEvent.ACTION_MOVE);
        }
        if (e.getActionMasked() == MotionEvent.ACTION_DOWN) requestUnbufferedDispatch(e);
        if (mac && handleMouseEvent(e, getWidth(), getHeight(), false)) return true;
        if (mac && e.getActionMasked() == MotionEvent.ACTION_DOWN) mouseHasLast = false;
        noteEdge(e);
        android.graphics.Matrix back = null;
        if (hasPoseSource && canPose()) {
            synchronized (lock) {
                if (away) return true;
                if (posed) back = new android.graphics.Matrix(poseBack);
            }
        }
        if (back == null) return touch(e);
        MotionEvent on = MotionEvent.obtain(e);
        on.transform(back);
        try {
            return touch(on);
        } finally {
            on.recycle();
        }
    }

    private final MouseState mice = new MouseState(this);
    private MouseState.Device penDevice;

    private void penAsMouse(MotionEvent e) {
        if (!penMouse || mac || (penDevice != null && penDevice.id == e.getDeviceId())) return;
        android.view.InputDevice d = e.getDevice();
        if (d == null) return;
        penDevice = MouseState.Device.pen(d.getId(), d.getVendorId(), d.getProductId(), d.getDescriptor(), d.getName());
        mouseDevicesChanged();
    }

    void mouseDevicesChanged() {
        if (vision != null) return;
        java.util.List<MouseState.Device> devices = Mouse.devices();
        if (penDevice != null) {
            if (android.view.InputDevice.getDevice(penDevice.id) == null) penDevice = null;
            else devices.add(penDevice);
        }
        mice.devicesChanged(devices);
        updateMouseCapture();
    }

    void mouseFocus(boolean active) {
        mice.focus(active);
        updateMouseCapture();
    }

    private int mouseSlot(int id) {
        int slot = mice.slot(id);
        if (slot >= 0) return slot;
        mouseDevicesChanged();
        return mice.slot(id);
    }

    boolean mouseKey(android.view.KeyEvent e) {
        int bit = MouseState.button(e.getSource(), e.getKeyCode(), e.getScanCode());
        if (bit == 0) return false;
        int slot = mouseSlot(e.getDeviceId());
        if (slot < 0) return MouseState.mouseSource(e.getSource());
        if (e.getRepeatCount() == 0 && (e.getAction() == android.view.KeyEvent.ACTION_UP
                || e.getAction() == android.view.KeyEvent.ACTION_DOWN))
            mice.key(e.getEventTime() * 1_000_000L, slot, bit, e.getAction() == android.view.KeyEvent.ACTION_DOWN);
        return true;
    }

    @Override public boolean onCapturedPointerEvent(MotionEvent e) {
        if (watch || mac || vision != null) return false;
        if (e.isFromSource(android.view.InputDevice.SOURCE_TOUCHPAD) && link.gamepad.touch(e)) return true;
        return Mouse.motion(e) && mouseEvent(e, true);
    }

    private boolean mouseEvent(MotionEvent e, boolean captured) {
        if (!mice.active()) return true;
        int slot = mouseSlot(e.getDeviceId());
        if (slot >= 0) Mouse.samples(mice, slot, e, captured);
        return true;
    }

    @Override public void mouseDevice(int slot, MouseState.Device device) {
        link.mouseDevice(slot, device);
        if (device != null && !hasPointerCapture() && mice.shouldCapture()) updateMouseCapture();
    }

    @Override public void mouseReport(long nanos, int slot, int buttons, float dx, float dy, float sx, float sy) {
        link.mouseReport(nanos, slot, buttons, dx, dy, sx, sy);
    }

    private void updateMouseCapture() {
        if (!mice.shouldCapture()) {
            if (hasPointerCapture()) releasePointerCapture();
        } else if (!hasPointerCapture() && hasWindowFocus()) {
            setFocusableInTouchMode(true);
            if (requestFocus()) requestPointerCapture();
        }
    }

    @Override public void onPointerCaptureChange(boolean captured) {
        super.onPointerCaptureChange(captured);
        if (captured) updateMouseCapture();
        else mice.reset();
    }

    private boolean touch(MotionEvent e) {
        if (link == null) return false;
        if (handlePowerTouch(e)) return true;
        if (zoomButton != null && !padDesktop() && zoomTouch(e)) return true;
        trackScroll(e);
        if (menuBar != null && touchMode != MacTouchMode.TRACKPAD) {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                synchronized (lock) {
                    if (mouseButtons == 0 && menuBar.begin(e, screen, link)) return true;
                }
            } else if (menuBar.follow(e)) return true;
        }
        sendDirect(e);
        return true;
    }

    private boolean handlePowerTouch(MotionEvent e) {
        int action = e.getActionMasked();
        synchronized (lock) {
            if (splashStart != 0) {
                if (up(SystemClock.uptimeMillis()) && splashFade == 0 && action == MotionEvent.ACTION_DOWN) {
                    splashFade = SystemClock.uptimeMillis();
                    post(this::keepMoving);
                }
                return true;
            }
        }
        if (action == MotionEvent.ACTION_DOWN && !panelOn) {
            waking = true;
            refreshControls();
            wakingPressed = !lockGate.wantsAwake();
            if (wakingPressed) link.key(PanelLink.USAGE_POWER, true);
        }
        if (waking) {
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                waking = false;
                refreshControls();
                if (wakingPressed) link.key(PanelLink.USAGE_POWER, false);
                wakingPressed = false;
            }
            return true;
        }
        return false;
    }

    private void sendDirect(MotionEvent e) {
        if (touchMode != MacTouchMode.MOUSE) {
            sendContacts(e);
        } else if (mouseButtons == 0) {
            if (e.getActionMasked() == MotionEvent.ACTION_DOWN) {
                synchronized (lock) {
                    touchMouse.start(e, screen, link);
                }
            } else touchMouse.follow(e);
        }
    }

    private void reconcileStaleStylus(long nanos, boolean stylusDown) {
        if (stylusDown ? pen.cancelStroke() : pen.reset()) {
            link.pointer(nanos, 0, 0, 0f, 0f);
        }
        if (stylusPointerId >= 0) {
            link.stylus(nanos, PanelLink.STYLUS_CANCEL, 0, stylusX, stylusY, 0f, 0f, 0f);
            stylusPointerId = -1;
        }
    }

    private void sendContacts(MotionEvent e) {
        int action = e.getActionMasked();
        switch (action) {
            case MotionEvent.ACTION_DOWN:
                slots.onPrimaryDown(timeOf(e));
                reconcileStaleStylus(timeOf(e), e.getPointerCount() > 0 && isStylus(e, 0));
            case MotionEvent.ACTION_POINTER_DOWN: {
                releaseHeld(false, heldX, heldY, heldAt);
                int i = e.getActionIndex();
                if (penMouse && isStylus(e, i) && pen.strokeBegins(e.getPointerId(i), penButton(e))) {
                    penPointer(e, i, PenState.RIGHT);
                } else if (!penMouse && isStylus(e, i)) {
                    int pid = e.getPointerId(i);
                    if (stylusPointerId >= 0 && stylusPointerId != pid) {
                        link.stylus(timeOf(e), PanelLink.STYLUS_CANCEL, 0, stylusX, stylusY, 0f, 0f, 0f);
                    }
                    stylusPointerId = pid;
                    sendStylusSample(timeOf(e), PanelLink.STYLUS_DOWN, true, true, e, i, -1);
                } else {
                    int f = slots.fingerOf(e.getPointerId(i), true);
                    if (f < 0) break;
                    if (action == MotionEvent.ACTION_DOWN && inTopPull(e.getY(i))) {
                        heldFinger = f;
                        heldPointer = e.getPointerId(i);
                        heldX = e.getX(i);
                        heldY = e.getY(i);
                        heldAt = timeOf(e);
                        postDelayed(releaseHeld, HOLD_MS);
                        break;
                    }
                    rim.begin(f, timeOf(e), e.getX(i), e.getY(i), atRim(e.getY(i)),
                            ViewConfiguration.get(getContext()).getScaledTouchSlop(), slots.alone(f));
                }
                break;
            }
            case MotionEvent.ACTION_MOVE:
                if (stillHeld(e)) break;
                for (int h = 0; h <= e.getHistorySize(); ++h) {
                    boolean last = h == e.getHistorySize();
                    long at = last ? timeOf(e) : timeOf(e, h);
                    for (int i = 0; i < e.getPointerCount(); ++i) {
                        if (pen.rightStroke(e.getPointerId(i))) {
                            if (last) penPointer(e, i, PenState.RIGHT);
                            continue;
                        }
                        if (!penMouse && isStylus(e, i)) {
                            if (stylusPointerId >= 0 && e.getPointerId(i) == stylusPointerId) {
                                sendStylusSample(at, PanelLink.STYLUS_MOVE, true, true, e, i, last ? -1 : h);
                            }
                            continue;
                        }
                        int f = slots.fingerOf(e.getPointerId(i), false);
                        if (f < 0) continue;
                        float x = last ? e.getX(i) : e.getHistoricalX(i, h);
                        float y = last ? e.getY(i) : e.getHistoricalY(i, h);
                        if (rim.move(f, x, y)) send(at, f, PanelLink.MOVE, x, y);
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                releaseHeld(false, heldX, heldY, heldAt);
                int i = e.getActionIndex();
                boolean canceled = (e.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
                if (pen.strokeEnds(e.getPointerId(i))) {
                    penPointer(e, i, 0);
                } else if (!penMouse && isStylus(e, i)) {
                    if (stylusPointerId >= 0 && e.getPointerId(i) == stylusPointerId) {
                        int phase = canceled ? PanelLink.STYLUS_CANCEL : PanelLink.STYLUS_UP;
                        sendStylusSample(timeOf(e), phase, false, false, e, i, -1);
                        stylusPointerId = -1;
                    }
                } else {
                    int f = slots.fingerOf(e.getPointerId(i), false);
                    if (f >= 0) {
                        if (canceled) {
                            if (!rim.cancel(f)) send(timeOf(e), f, PanelLink.CANCEL, e.getX(i), e.getY(i));
                        } else {
                            rim.up(f);
                            send(timeOf(e), f, PanelLink.UP, e.getX(i), e.getY(i));
                        }
                        slots.release(f);
                    }
                }
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                if (heldFinger >= 0) {
                    removeCallbacks(releaseHeld);
                    slots.release(heldFinger);
                    heldFinger = -1;
                }
                reconcileStaleStylus(timeOf(e), false);
                slots.cancelPhysical(timeOf(e));
                break;
            default:
                break;
        }
    }
}
