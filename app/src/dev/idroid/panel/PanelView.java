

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

final class PanelView extends SurfaceView implements SurfaceHolder.Callback, PanelLink.Listener {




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
    private final boolean watch;
    private final boolean mac;
    private static final float WATCH_FILL = 0.70f;
    static final float WATCH_CORNER = 0.2f;
    private volatile float pixelScale;
    private final ZoomButton zoomButton;
    private final SharedPreferences phoneDisplayPrefs;
    private volatile boolean pixelPerfect;
    private boolean nativeSizeLayout;
    private final SharedPreferences.OnSharedPreferenceChangeListener phoneDisplayChanged = (prefs, key) -> {
        if (key == null || PhoneDisplay.PIXEL_PERFECT.equals(key)) refreshPixelPerfect(prefs);
    };
    private static final float ZOOM_MOST = 4f, ZOOM_BUTTON_DP = 44f, ZOOM_BUTTON_MARGIN_DP = 14f;
    static final String PAD_ZOOM = "pad_zoom_panel";
    private boolean zoomTakes = true;
    private float zoom = 1f;
    private float zoomX = 0.5f, zoomY = 0.5f;
    private boolean zooming;
    private float zoomFrom, zoomSpan, zoomAtX, zoomAtY;
    private Runnable onLayout;
    private final android.graphics.Path outline = new android.graphics.Path();
    private final android.graphics.Matrix pose = new android.graphics.Matrix(), poseBack = new android.graphics.Matrix();
    private boolean posed, away;
    private static final int MAX_FINGERS = 5;
    private static final float RIM_MM = 8f, TOP_PULL_MM = 14f;
    private static final long HOLD_MS = 70;
    private static final float GESTURE_EXCLUSION_HEIGHT_DP = 200f;
    private static final float GESTURE_EXCLUSION_WIDTH_DP = 48f;
    private static final long SPLASH_AFTER_MS = 300, SPLASH_FADE_MS = 500;
    private static final float SPLASH_WIDTH = 0.22f;
    private static final long READY_AT_LATEST_MS = 120_000;
    private static final long WATCH_READY_MS = 45_000;
    private static final long MAC_READY_MS = 12_000;
    private final long readyAtLatest;
    private static final long QUIET_MS = 300, MOVING_MS = 1500, NO_FRAMES_MS = 3000, EARLY_FRAMES = 2;

    private final Object lock = new Object();
    private Bitmap frame;
    private final Matrix frameMatrix = new Matrix();
    private boolean portraitLocked;
    private int quarterTurns;
    private boolean surfaceReady;
    private SurfaceHolder externalHolder;
    private int externalWidth, externalHeight;
    private boolean surfaceCleared;
    private boolean trackpadDrawn;
    private volatile boolean panelOn = true;
    private BootStats stats;
    private long linkBaseline;

    void observe(PanelLink source, BootStats boot, boolean fresh) {
        boolean resetOrientation = false;
        synchronized (lock) {
            if (link != source) return;
            stats = boot;
            linkBaseline = linkFrames;
            if (boot != null && !fresh) {
                boot.resume(android.os.SystemClock.elapsedRealtime(), DisplayLink.frames());
                if (orientationSyncedBoot == boot) orientationSynced = true;
            } else if (fresh) {
                orientationSynced = false;
                orientationSyncedBoot = null;
                orientationResyncPosted = false;
                readyStamp = 0;
                resetOrientation = true;
            }
        }
        if (resetOrientation) removeCallbacks(orientationResync);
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
    private boolean ready;
    private boolean early;
    private long framesAtConnect;
    private long connectedAt;
    private ReadyRedraw readyRedraw;
    private long readyAt, framesAtReady, framesSeen, lastFrameAt, firstFrameAt;
    private long linkFrames;
    private volatile long laidOutSize;
    private final RectF screen = new RectF();
    private int exclusionWidth, exclusionHeight;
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
    static final String MAC_TRACKPAD = "mac_trackpad";
    private final SharedPreferences macTouchPrefs;
    private final SharedPreferences.OnSharedPreferenceChangeListener macTouchChanged = (prefs, key) -> {
        if (key == null || MAC_TRACKPAD.equals(key)) refreshMacTouchMode();
    };

    private final SharedPreferences padZoomPrefs;
    private final SharedPreferences.OnSharedPreferenceChangeListener padZoomChanged = (prefs, key) -> {
        if (key == null || PAD_ZOOM.equals(key)) {
            boolean takes = prefs.getBoolean(PAD_ZOOM, true);

            post(() -> applyZoomTakes(takes));
        }
    };
    private boolean relativeTouch;
    private final int[] pointerOfFinger = new int[MAX_FINGERS];
    private final float[] fingerX = new float[MAX_FINGERS], fingerY = new float[MAX_FINGERS];
    private int stylusPointerId = -1;
    private float stylusX, stylusY;
    private boolean mouseHasLast;
    private float mouseLastX, mouseLastY;
    private int mouseButtons;
    private boolean mouseSplashPress;
    private volatile boolean naturalScroll;
    private static volatile long layerFramesAtBoot;
    private boolean waking;
    private volatile String status = "", statusDetail = "";
    private volatile boolean failed;
    private final Object drawLock = new Object();
    private PanelLink link;

    private final BootAnimation animation = new BootAnimation();
    private long downSince = SystemClock.uptimeMillis();
    private long splashStart;
    private long splashFade;
    private final Runnable bootChime = () -> BootChime.play(getContext());
    private boolean orientationSynced;
    private static volatile BootStats orientationSyncedBoot;
    private boolean orientationResyncPosted;
    private volatile Runnable onOrientationResynced;
    private long readyStamp;
    private final Runnable orientationResync = () -> {
        synchronized (lock) { orientationResyncPosted = false; }
        updateQuarterTurns(getWidth(), getHeight());
        PanelLink target;
        synchronized (lock) { target = link; }
        if (target != null) target.resyncOrientation();
        Runnable told = onOrientationResynced;
        if (told != null) told.run();
    };
    private final Runnable pendingRotationLayout = () -> {
        int w = getWidth(), h = getHeight();
        if (w > 0 && h > 0) {
            layoutScreen(w, h);
            draw();
        }
    };
    private boolean ticking;
    private final Choreographer.FrameCallback tick = nanos -> {
        ticking = false;
        draw();
        keepMoving();
    };

    PanelView(Context context) {
        super(context);
        Device device = Device.current(context);
        watch = device == Device.WATCH;
        mac = device == Device.MAC;
        phoneDisplayPrefs = device == Device.PHONE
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
        zoomButton = device == Device.PAD ? new ZoomButton(context) : null;
        if (padZoomPrefs != null)
            zoomTakes = padZoomPrefs.getBoolean(PAD_ZOOM, true);
        if (zoomButton != null && !zoomTakes)
            zoomButton.setContentDescription(context.getString(R.string.pad_zoom_panel));
        getHolder().addCallback(this);
        textPaint.setColor(Color.LTGRAY);
        textPaint.setTextAlign(Paint.Align.CENTER);
        java.util.Arrays.fill(pointerOfFinger, -1);
        relativeTouch = wantsRelativeTouch();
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
        if (requestedHz > 0) applyRateNow();
    }

    @Override
    protected void onDetachedFromWindow() {
        if (phoneDisplayPrefs != null) {
            phoneDisplayPrefs.unregisterOnSharedPreferenceChangeListener(phoneDisplayChanged);
        }
        if (macTouchPrefs != null) macTouchPrefs.unregisterOnSharedPreferenceChangeListener(macTouchChanged);
        if (padZoomPrefs != null) padZoomPrefs.unregisterOnSharedPreferenceChangeListener(padZoomChanged);
        getContext().getContentResolver().unregisterContentObserver(saverObserver);
        removeCallbacks(bootChime);
        super.onDetachedFromWindow();
    }

    @Override
    public void onWindowFocusChanged(boolean hasWindowFocus) {
        super.onWindowFocusChanged(hasWindowFocus);
        if (hasWindowFocus && requestedHz > 0) applyRateNow();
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
        draw();
    }

    void clearFailure() {
        layerFramesAtBoot = DisplayLink.frames();
        requestedHz = 0;
        failed = false;
        status = "";
        statusDetail = "";
        draw();
    }

    void setLink(PanelLink link) {
        int q;
        synchronized (lock) {
            this.link = link;
            q = quarterTurns;
        }
        if (link != null) link.setDisplayQuarterTurns(q);
        onConnection(link, false);
    }






    boolean orientationSettled() {
        synchronized (lock) { return quarterTurns == 0 || (orientationSynced && !orientationResyncPosted); }
    }


    void onOrientationResynced(Runnable r) {
        onOrientationResynced = r;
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
    }



    void setPortraitLocked(boolean locked) {
        if (portraitLocked == locked) return;
        cancelTouches();
        portraitLocked = locked;
        syncRotation();
    }

    private int updateQuarterTurns(int width, int height) {
        int q = 0;
        if (!watch && !mac && !portraitLocked) {
            Display d = getDisplay();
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
        if (Build.VERSION.SDK_INT >= 29) updateGestureExclusion(right - left, bottom - top);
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

    private void updateControls() {
        if (zoomButton != null) zoomButton.setVisibility(!failed && showsIos() ? VISIBLE : INVISIBLE);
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
        if (!showsIos()) {
            if (exclusionActive || exclusionWidth != 0) {
                exclusionActive = false;
                exclusionWidth = exclusionHeight = 0;
                setSystemGestureExclusionRects(Collections.emptyList());
            }
            return;
        }
        if (width <= 0 || height <= 0) return;
        float density = getResources().getDisplayMetrics().density;
        if (exclusionActive && width == exclusionWidth && height == exclusionHeight
                && density == exclusionDensity) return;
        int exclW = Math.min(width / 2, (int) Math.ceil(GESTURE_EXCLUSION_WIDTH_DP * density));
        int exclH = Math.min(height, (int) (GESTURE_EXCLUSION_HEIGHT_DP * density));
        if (exclW <= 0 || exclH <= 0) return;
        exclusionActive = true;
        exclusionWidth = width;
        exclusionHeight = height;
        exclusionDensity = density;
        int exclTop = (height - exclH) / 2;
        setSystemGestureExclusionRects(Collections.singletonList(
                new Rect(0, exclTop, exclW, exclTop + exclH)));
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        boolean hasExternal;
        synchronized (lock) {
            surfaceReady = true;
            surfaceCleared = false;
            trackpadDrawn = false;
            downSince = SystemClock.uptimeMillis();
            hasExternal = externalHolder != null;
        }
        if (!hasExternal) {
            DisplayLink.surface(this, holder.getSurface());
            syncCursorLayer();
            placeLayer();
            applyRateNow();
        }
        draw();
        keepMoving();
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        boolean hasExternal;
        synchronized (lock) {
            hasExternal = externalHolder != null;
            surfaceCleared = false;
            if (hasExternal) trackpadDrawn = false;
        }
        if (!hasExternal) layoutScreen(width, height);
        draw();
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
                surfaceCleared = false;
                trackpadDrawn = false;
                hasExternal = externalHolder != null;
            }
            if (!hasExternal) DisplayLink.surface(this, null);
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
                if (targetChanged) surfaceCleared = false;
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
                relativeTouch = wantsRelativeTouch();
            }
            if (targetChanged) {
                DisplayLink.surface(this, activeView, activeSurface);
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


    private void layoutScreen(int width, int height) {
        int q = updateQuarterTurns(width, height);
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
            w *= WATCH_FILL;
            if (panelWidth == 0) panelWidth = Device.WATCH.panelWidth;
            if (w >= 2 * panelWidth) w = (float) Math.floor(w / panelWidth) * panelWidth;
        }
        h = w / displayAspect;
        boolean nativeSize = pixelPerfect && frameWidth > 0 && frameHeight > 0
                && frameWidth <= width && frameHeight <= height;
        if (nativeSize) {
            w = frameWidth;
            h = frameHeight;
        } else if (!watch && !mac && zoomButton == null && Math.abs(width / displayAspect - height) <= width / 320f) {

            w = width;
            h = height;
        }
        laidOutSize = hostSize;
        float left = (width - w) / 2, top = (height - h) / 2;
        int l, t, r, b;
        synchronized (lock) {
            if (zoomButton != null && zoom > 1f) {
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
            screen.set(l, t, r, b);
            nativeSizeLayout = nativeSize;
            outline.rewind();
            if (watch) outline.addRoundRect(screen, (r - l) * WATCH_CORNER, (r - l) * WATCH_CORNER, android.graphics.Path.Direction.CW);
        }
        pixelScale = panelWidth > 0 ? (r - l) / (float) panelWidth : 0;
        placeLayer();
        Runnable told = onLayout;
        if (told != null) post(told);
    }

    void pose(android.graphics.Matrix m, boolean away) {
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

    private boolean wantsRelativeTouch() {
        return macTouchPrefs != null && (externalHolder != null || macTouchPrefs.getBoolean(MAC_TRACKPAD, false));
    }

    private void refreshMacTouchMode() {
        boolean relative = wantsRelativeTouch();
        if (relative == relativeTouch) return;
        cancelContacts(SystemClock.uptimeMillis() * 1000000L);
        relativeTouch = relative;
    }

    private void cancelContacts(long now) {
        endFling();
        if (link == null) return;
        for (int f = 0; f < MAX_FINGERS; f++) {
            if (pointerOfFinger[f] < 0) continue;
            link.touch(now, f, PanelLink.CANCEL, fingerX[f], fingerY[f], relativeTouch);
            pointerOfFinger[f] = -1;
        }
        if (stylusPointerId >= 0) {
            link.stylus(now, PanelLink.STYLUS_CANCEL, 0, stylusX, stylusY, 0f, 0f, 0f);
            stylusPointerId = -1;
        }
        if (waking) {
            waking = false;
            refreshControls();
            link.key(PanelLink.USAGE_POWER, false);
        }
    }

    void cancelTouches() {
        long now = SystemClock.uptimeMillis() * 1000000L;
        cancelContacts(now);
        if (link == null) return;
        mouseHasLast = false;
        mouseSplashPress = false;
        if (mouseButtons != 0) {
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

    private void placeLayer() {
        int l, t, w, h, q;
        float alpha;
        synchronized (lock) {
            l = Math.round(screen.left);
            t = Math.round(screen.top);
            w = Math.round(screen.right) - l;
            h = Math.round(screen.bottom) - t;
            q = quarterTurns;
            alpha = shown(SystemClock.uptimeMillis());
        }
        DisplayLink.alpha(this, failed ? 0 : alpha);
        DisplayLink.panel(this, l, t, w, h, q, panelOn);
    }

    private void draw() {
        synchronized (drawLock) {
            float alpha;
            boolean byFrame;
            boolean triggerOrientationResync = false;
            SurfaceHolder target;
            boolean showTrackpad;
            boolean layerOnScreen = DisplayLink.onScreen(this);
            synchronized (lock) {
                target = externalHolder != null ? externalHolder : (surfaceReady ? getHolder() : null);
                if (target == null) return;
                if (layerOnScreen) frame = null;
                showTrackpad = externalHolder != null && surfaceReady;
                byFrame = frame == null;
            }
            if (byFrame) layoutByFrameSize();
            boolean needCanvas;
            long now;
            float shown;
            synchronized (lock) {
                target = externalHolder != null ? externalHolder : (surfaceReady ? getHolder() : null);
                if (target == null) return;
                showTrackpad = externalHolder != null && surfaceReady && !trackpadDrawn;
                now = SystemClock.uptimeMillis();
                shown = iosShown(now);
                boolean empty = !failed && frame == null && splashStart == 0;
                needCanvas = !empty || !surfaceCleared;
                alpha = shown(now);
                if (!failed && alpha > 0f && !orientationSynced) {
                    orientationSynced = true;
                    orientationResyncPosted = true;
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
                    try {
                        synchronized (lock) {
                            c.drawColor(Color.BLACK);
                            c.save();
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
                                    if (shown < 1f) {
                                        Paint cp = new Paint(bitmapPaint);
                                        cp.setAlpha((int) (255 * shown));
                                        c.drawBitmap(cursorBitmap, null, dst, cp);
                                    } else {
                                        c.drawBitmap(cursorBitmap, null, dst, bitmapPaint);
                                    }
                                }
                                if (splashStart != 0) drawSplash(c, splashTime(now), frame != null ? 1 - shown : 1);
                            }
                            c.restore();
                            surfaceCleared = !failed && frame == null && splashStart == 0;
                        }
                    } finally {
                        try { target.unlockCanvasAndPost(c); } catch (IllegalStateException | IllegalArgumentException ignored) { }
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
            c.drawText("Trackpad", w / 2f, h * 0.48f, p);
            p.setColor(0xFF6E6E73);
            p.setTextSize(12f * d);
            c.drawText("1 finger move \u00b7 Tap click \u00b7 2 fingers right-click & scroll",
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
            setContentDescription(context.getString(R.string.pad_zoom_guest));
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


    private void setZoomTakes(boolean takes) {
        if (padZoomPrefs != null) padZoomPrefs.edit().putBoolean(PAD_ZOOM, takes).apply();


        if (padZoomPrefs == null) applyZoomTakes(takes);
    }


    private void applyZoomTakes(boolean takes) {
        if (zoomTakes == takes) return;
        zoomTakes = takes;
        if (!takes) zooming = false;
        if (zoomButton != null) {
            zoomButton.setContentDescription(getContext().getString(takes ? R.string.pad_zoom_guest : R.string.pad_zoom_panel));
            zoomButton.invalidate();
        }
    }






    private boolean zoomTouch(MotionEvent e) {
        int action = e.getActionMasked();
        if (!zoomTakes) return false;
        if (!zooming) {
            if (action != MotionEvent.ACTION_POINTER_DOWN || e.getPointerCount() != 2) return false;
            cancelTouches();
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
        if (reset) cancelTouches();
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
                .setMaxLines(3)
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

    void onLayerShown() {
        if (!DisplayLink.onScreen(this)) return;
        boolean hadFrame;
        synchronized (lock) {
            if (link != null) link.releaseFrameBuffer();
            hadFrame = frame != null;
            frame = null;
        }
        if (hadFrame) draw();
    }

    private void keepMoving() {
        boolean moving, watching;
        synchronized (lock) {
            long now = SystemClock.uptimeMillis();
            boolean up = up(now);
            moving = (surfaceReady || externalHolder != null) && (splashStart == 0 ? !up
                    : splashFade != 0 || up || now - splashStart < (long) (BootAnimation.INTRO * 1000));
            watching = early && splashStart != 0 && !up;
        }
        if (moving && !ticking) {
            ticking = true;
            Choreographer.getInstance().postFrameCallback(tick);
        } else if (!moving && watching) {
            removeCallbacks(watchFrames);
            postDelayed(watchFrames, 100);
        }
    }

    private final Runnable watchFrames = this::keepMoving;

    void handOffEarly(boolean on) {
        synchronized (lock) {
            early = on;
        }
        post(this::keepMoving);
    }

    private float splashTime(long now) {
        return Math.min(BootAnimation.INTRO, (now - splashStart) / 1000f);
    }

    private float iosShown(long now) {
        if (!up(now)) {
            splashFade = 0;
            if (splashStart == 0 && now - downSince >= SPLASH_AFTER_MS) {
                splashStart = now;
                postDelayed(bootChime, (long) ((BootAnimation.APPLE_IN + 2f) * 1000));
            }
        } else if (splashStart != 0) {
            if (splashFade == 0 && homeShown(now) && now - splashStart >= (long) (BootAnimation.INTRO * 1000))
                splashFade = now;
            if (splashFade != 0 && now - splashFade >= SPLASH_FADE_MS) {
                splashStart = splashFade = 0;
                removeCallbacks(bootChime);
            }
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

    private boolean up(long now) {
        if (mac) return connected && (DisplayLink.frames() + linkFrames > 0 || now - connectedAt >= readyAtLatest);
        if (early && connected && DisplayLink.frames() + linkFrames - framesAtConnect >= EARLY_FRAMES) return true;
        return connected && (ready || now - connectedAt >= readyAtLatest);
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
        animation.draw(c, screen.centerX(), cy, unit, t);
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
                    .setMaxLines(2)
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
            synchronized (lock) {
                if (frame == null || frame.getWidth() != width || frame.getHeight() != height) {
                    frame = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888);
                    resized = true;
                }
                frame.copyPixelsFromBuffer(pixels);
                ++linkFrames;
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

    void applyBrightness(Activity a) {
        WindowBrightness.apply(a, guestBrightness);
    }

    @Override
    public void onBrightness(PanelLink source, int percent) {
        post(() -> {
            synchronized (lock) {
                if (link != source) return;
            }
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
            if (source == link) keepScreenOn(panelOn);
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
    public void onConnection(PanelLink source, boolean isConnected) {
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
            if (isConnected) framesAtConnect = DisplayLink.frames() + linkFrames;
            if (!isConnected) cursorVisible = false;
            if (wasUp) downSince = now;
        }
        if (!isConnected) onBrightness(source, -1);
        if (previous != null) removeCallbacks(previous);
        if (isConnected) {
            int q;
            synchronized (lock) { q = quarterTurns; }
            source.setDisplayQuarterTurns(q);
            postDelayed(next, readyAtLatest);
        }
        if (!isConnected) {
            DisplayLink.cursorPos(this, 0, 0, 0, 0, 0, 0, false);
            java.util.Arrays.fill(pointerOfFinger, -1);
            stylusPointerId = -1;
            mouseHasLast = false;
            mouseButtons = 0;
            mouseSplashPress = false;
        }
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
            endFling();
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

    private int fingerOf(int pointerId, boolean assign) {
        for (int f = 0; f < MAX_FINGERS; ++f)
            if (pointerOfFinger[f] == pointerId) return f;
        if (assign)
            for (int f = 0; f < MAX_FINGERS; ++f)
                if (pointerOfFinger[f] < 0) {
                    pointerOfFinger[f] = pointerId;
                    return f;
                }
        return -1;
    }

    private static long timeOf(MotionEvent e) {
        return android.os.Build.VERSION.SDK_INT >= 34 ? e.getEventTimeNanos() : e.getEventTime() * 1000000L;
    }

    private static long timeOf(MotionEvent e, int h) {
        return android.os.Build.VERSION.SDK_INT >= 34 ? e.getHistoricalEventTimeNanos(h) : e.getHistoricalEventTime(h) * 1000000L;
    }

    private float atRim(float py) {
        if (mac) return py;
        float band = mmToPx(RIM_MM);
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

    private int heldFinger = -1;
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
        if (pointerOfFinger[f] < 0 || link == null) return;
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
        int i = e.findPointerIndex(pointerOfFinger[heldFinger]);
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
            case 1:  fingerX[finger] = 1f - v; fingerY[finger] = u;      break;
            case 2:  fingerX[finger] = 1f - u; fingerY[finger] = 1f - v; break;
            case 3:  fingerX[finger] = v;      fingerY[finger] = 1f - u; break;
            default: fingerX[finger] = u;      fingerY[finger] = v;      break;
        }
        link.touch(nanos, finger, phase, fingerX[finger], fingerY[finger], relativeTouch);
    }

    private static final int SYNTHETIC = -2;
    private static final float BACK_COMMIT_X = 0.6f;
    private static final int BACK_END_STEPS = 4;
    private static final long BACK_END_STEP_MS = 12;
    private int backFinger = -1;
    private boolean backEnding;
    private float backX, backY;

    boolean backStart(float touchX, float touchY) {
        if (!showsIos()) return false;
        if (backFinger >= 0) return true;
        endFling();
        int f = fingerOf(SYNTHETIC, true);
        if (f < 0) return true;
        backFinger = f;
        backEnding = false;
        backX = 0f;
        backY = panelY(touchY);
        sendBackTouch(f, PanelLink.DOWN, 0f, backY);
        backMove(touchX, touchY);
        return true;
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
        if (!backHeld() || backEnding) return;
        float x;
        synchronized (lock) {
            x = (touchX - screen.left) / screen.width();
        }
        backX = Math.max(0f, Math.min(1f, x));
        backY = panelY(touchY);
        sendBackTouch(backFinger, PanelLink.MOVE, backX, backY);
    }

    void backEnd(boolean commit) {
        if (!backHeld() || backEnding) return;
        backEnding = true;
        final int f = backFinger;
        final float from = backX, to = commit ? Math.max(backX, BACK_COMMIT_X) : 0f;
        for (int s = 1; s <= BACK_END_STEPS; ++s) {
            final int step = s;
            postDelayed(() -> {
                if (backFinger != f || !backHeld()) return;
                backX = from + (to - from) * step / BACK_END_STEPS;
                sendBackTouch(f, PanelLink.MOVE, backX, backY);
                if (step == BACK_END_STEPS) {
                    sendBackTouch(f, PanelLink.UP, backX, backY);
                    pointerOfFinger[f] = -1;
                    backFinger = -1;
                }
            }, s * BACK_END_STEP_MS);
        }
    }

    private int switcherPointer = 32;

    void appSwitcher() {
        if (!showsIos()) return;
        for (int pointer : pointerOfFinger) if (pointer != -1) return;
        endFling();
        final int id = ++switcherPointer;
        final int f = fingerOf(id, true);
        if (f < 0) return;
        fingerX[f] = 0.5f;
        fingerY[f] = 1f;
        link.touch(System.nanoTime(), f, PanelLink.DOWN, fingerX[f], fingerY[f], false);
        for (int i = 1; i <= 28; i++) {
            float remaining = 1f - i / 28f;
            final float y = 0.62f + 0.38f * remaining * remaining;
            postDelayed(() -> {
                if (pointerOfFinger[f] != id) return;
                fingerY[f] = y;
                link.touch(System.nanoTime(), f, PanelLink.MOVE, fingerX[f], y, false);
            }, i * 16L);
        }
        postDelayed(() -> {
            if (pointerOfFinger[f] != id) return;
            link.touch(System.nanoTime(), f, PanelLink.UP, fingerX[f], fingerY[f], false);
            pointerOfFinger[f] = -1;
        }, 28 * 16L + 300);
    }

    void home() {
        if (!showsIos()) return;
        link.key(PanelLink.USAGE_HOME, true);
        link.key(PanelLink.USAGE_HOME, false);
    }

    boolean showsIos() {
        if (link == null || !panelOn || waking) return false;
        synchronized (lock) {
            return connected && splashStart == 0;
        }
    }

    private boolean backHeld() {
        if (backFinger >= 0 && pointerOfFinger[backFinger] != SYNTHETIC) backFinger = -1;
        return backFinger >= 0;
    }

    private float panelY(float py) {
        synchronized (lock) {
            return Math.max(0f, Math.min(1f, (py - screen.top) / screen.height()));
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
        if (!mac || link == null || !isMouseEvent(e)) return false;
        int action = e.getActionMasked();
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
        if (action == MotionEvent.ACTION_SCROLL) {
            float vy = e.getAxisValue(MotionEvent.AXIS_VSCROLL);
            float hx = e.getAxisValue(MotionEvent.AXIS_HSCROLL);
            if (vy != 0f || hx != 0f) {
                float sign = naturalScroll ? -1f : 1f;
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
            if (mouseButtons != 0) {
                mouseButtons = 0;
                link.pointer(timeOf(e), 0, 0, 0f, 0f);
            }
            return true;
        }
        float x = e.getX(), y = e.getY();
        int buttons = mouseButtonMask(e);
        float[] pt = new float[2];
        synchronized (lock) {
            if (!ExternalTrackpad.normalizeMouse(x, y, viewW, viewH,
                    externalHolder != null, fromExternal,
                    screen.left, screen.top, screen.width(), screen.height(), pt)) {
                return true;
            }
        }
        float nx = pt[0], ny = pt[1];
        if (!mouseHasLast || nx != mouseLastX || ny != mouseLastY || buttons != mouseButtons) {
            mouseLastX = nx;
            mouseLastY = ny;
            mouseHasLast = true;
            mouseButtons = buttons;
            link.pointer(timeOf(e), buttons, PanelLink.POINTER_ABSOLUTE, nx, ny);
        }
        return true;
    }

    @Override
    public boolean onGenericMotionEvent(MotionEvent e) {
        int action = e.getActionMasked();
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
        }
        if (e.getToolType(i) == MotionEvent.TOOL_TYPE_ERASER) flags |= PanelLink.STYLUS_FLAG_ERASER;
        int buttons = e.getButtonState();
        if ((buttons & (MotionEvent.BUTTON_STYLUS_PRIMARY | MotionEvent.BUTTON_STYLUS_SECONDARY)) != 0) {
            flags |= PanelLink.STYLUS_FLAG_BARREL;
        }
        link.stylus(nanos, phase, flags, x, y, clampedPressure, tiltFromVerticalRad, azimuthRad);
    }

    @Override
    public boolean onHoverEvent(MotionEvent e) {
        if (link == null || mac || !showsIos()) return super.onHoverEvent(e);
        if (e.getPointerCount() <= 0 || !isStylus(e, 0)) return super.onHoverEvent(e);
        android.graphics.Matrix back = null;
        if (canPose()) {
            synchronized (lock) {
                if (away) return true;
                if (posed) back = new android.graphics.Matrix(poseBack);
            }
        }
        MotionEvent on = back == null ? e : MotionEvent.obtain(e);
        if (back != null) on.transform(back);
        try {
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

    @Override
    public boolean onTouchEvent(MotionEvent e) {
        if (mac && handleMouseEvent(e, getWidth(), getHeight(), false)) return true;
        noteEdge(e);
        android.graphics.Matrix back = null;
        if (canPose()) {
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

    private boolean touch(MotionEvent e) {
        if (link == null) return false;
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
            link.key(PanelLink.USAGE_POWER, true);
        }
        if (waking) {
            if (action == MotionEvent.ACTION_UP || action == MotionEvent.ACTION_CANCEL) {
                waking = false;
                refreshControls();
                link.key(PanelLink.USAGE_POWER, false);
            }
            return true;
        }
        if (zoomButton != null && zoomTouch(e)) return true;
        trackScroll(e);
        switch (action) {
            case MotionEvent.ACTION_DOWN:
            case MotionEvent.ACTION_POINTER_DOWN: {
                releaseHeld(false, heldX, heldY, heldAt);
                int i = e.getActionIndex();
                if (!mac && isStylus(e, i)) {
                    int pid = e.getPointerId(i);
                    if (stylusPointerId >= 0 && stylusPointerId != pid) {
                        link.stylus(timeOf(e), PanelLink.STYLUS_CANCEL, 0, stylusX, stylusY, 0f, 0f, 0f);
                    }
                    stylusPointerId = pid;
                    sendStylusSample(timeOf(e), PanelLink.STYLUS_DOWN, true, true, e, i, -1);
                } else {
                    int f = fingerOf(e.getPointerId(i), true);
                    if (f < 0) break;
                    if (action == MotionEvent.ACTION_DOWN && inTopPull(e.getY(i))) {
                        heldFinger = f;
                        heldX = e.getX(i);
                        heldY = e.getY(i);
                        heldAt = timeOf(e);
                        postDelayed(releaseHeld, HOLD_MS);
                        break;
                    }
                    send(timeOf(e), f, PanelLink.DOWN, e.getX(i), atRim(e.getY(i)));
                }
                break;
            }
            case MotionEvent.ACTION_MOVE:
                if (stillHeld(e)) break;
                for (int h = 0; h <= e.getHistorySize(); ++h) {
                    boolean last = h == e.getHistorySize();
                    long at = last ? timeOf(e) : timeOf(e, h);
                    for (int i = 0; i < e.getPointerCount(); ++i) {
                        if (!mac && isStylus(e, i)) {
                            if (stylusPointerId >= 0 && e.getPointerId(i) == stylusPointerId) {
                                sendStylusSample(at, PanelLink.STYLUS_MOVE, true, true, e, i, last ? -1 : h);
                            }
                            continue;
                        }
                        int f = fingerOf(e.getPointerId(i), false);
                        if (f < 0) continue;
                        if (last) send(at, f, PanelLink.MOVE, e.getX(i), e.getY(i));
                        else send(at, f, PanelLink.MOVE, e.getHistoricalX(i, h), e.getHistoricalY(i, h));
                    }
                }
                break;
            case MotionEvent.ACTION_UP:
            case MotionEvent.ACTION_POINTER_UP: {
                releaseHeld(false, heldX, heldY, heldAt);
                int i = e.getActionIndex();

                boolean canceled = (e.getFlags() & MotionEvent.FLAG_CANCELED) != 0;
                if (!mac && isStylus(e, i)) {
                    if (stylusPointerId >= 0 && e.getPointerId(i) == stylusPointerId) {
                        int phase = canceled ? PanelLink.STYLUS_CANCEL : PanelLink.STYLUS_UP;
                        sendStylusSample(timeOf(e), phase, false, false, e, i, -1);
                        stylusPointerId = -1;
                    }
                } else {
                    int f = fingerOf(e.getPointerId(i), false);
                    if (f >= 0) {
                        int phase = canceled ? PanelLink.CANCEL : PanelLink.UP;
                        send(timeOf(e), f, phase, e.getX(i), e.getY(i));
                        pointerOfFinger[f] = -1;
                    }
                }
                break;
            }
            case MotionEvent.ACTION_CANCEL:
                if (heldFinger >= 0) {
                    removeCallbacks(releaseHeld);
                    pointerOfFinger[heldFinger] = -1;
                    heldFinger = -1;
                }
                for (int i = 0; i < e.getPointerCount(); ++i) {
                    if (!mac && isStylus(e, i)) {
                        if (stylusPointerId >= 0 && e.getPointerId(i) == stylusPointerId) {
                            sendStylusSample(timeOf(e), PanelLink.STYLUS_CANCEL, false, false, e, i, -1);
                            stylusPointerId = -1;
                        }
                        continue;
                    }
                    int f = fingerOf(e.getPointerId(i), false);
                    if (f >= 0) {
                        send(timeOf(e), f, PanelLink.CANCEL, e.getX(i), e.getY(i));
                        pointerOfFinger[f] = -1;
                    }
                }
                break;
            default:
                break;
        }
        return true;
    }
}
