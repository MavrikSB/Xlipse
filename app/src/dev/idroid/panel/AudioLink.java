// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.AudioDeviceInfo;
import android.media.AudioFormat;
import android.media.AudioTimestamp;
import android.media.AudioTrack;
import android.os.Build;
import android.os.Process;
import android.util.Log;

import java.io.DataInputStream;
import java.io.File;
import java.io.IOException;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

final class AudioLink {
    private static final String TAG = "iDroidAudio";
    private static final int FORMAT = 0x55414449;
    private static final int IDLE_MS = 50;
    private static final int TARGET_MS = 25;
    private static final int BUFFER_MS = 60;
    private static final int MAX_LAG_MS = 120;
    private static final int MAX_SYNC_MS = 250;
    private static final int DEFAULT_HAL_MS = 25;
    private static final long FOCUS_RETRY_MS = 1000;

    interface Listener {
        void onPlaying();
        void onFocusLost();
    }

    private volatile Listener listener;
    private volatile boolean running = true;
    private boolean started;
    private File path;
    private volatile HostSocket socket;
    private Thread thread;
    private android.content.Context app;
    private volatile int latencyMs;

    private android.media.AudioManager audioManager;
    private static final class FocusClaim {
        final android.media.AudioFocusRequest request;
        final int generation;
        boolean abandoned;
        FocusClaim(android.media.AudioFocusRequest request, int generation) {
            this.request = request;
            this.generation = generation;
        }
    }
    private FocusClaim focus;
    private int focusGeneration;
    private float focusGain = 0f;
    private int focusGainSeq;
    private float appliedGain = -1f;
    private int appliedGainSeq = -1;
    private boolean focusGranted;
    private boolean focusPending;
    private volatile boolean focusLostForBurst;
    private boolean away;
    private volatile boolean askAgain;
    private volatile boolean trackWantsFocus;
    private long nextFocusRetryMs;

    private void onFocusChange(int generation, int change) {
        synchronized (this) {
            FocusClaim claim = focus;
            if (claim == null || claim.abandoned || claim.generation != generation) {
                Log.i(TAG, "audio focus change=" + change + " ignored (retired generation=" + generation + ")");
                return;
            }
            switch (change) {
                case android.media.AudioManager.AUDIOFOCUS_GAIN:
                    if (!running || !trackWantsFocus) {
                        abandonFocus();
                        break;
                    }
                    focusGranted = true;
                    focusPending = false;
                    focusLostForBurst = false;
                    setFocusGainLocked(1f);
                    break;
                case android.media.AudioManager.AUDIOFOCUS_LOSS_TRANSIENT_CAN_DUCK:
                    setFocusGainLocked(focusGranted ? 0.25f : 0f);
                    break;
                case android.media.AudioManager.AUDIOFOCUS_LOSS_TRANSIENT:
                    setFocusGainLocked(0f);
                    break;
                case android.media.AudioManager.AUDIOFOCUS_LOSS:
                    focusLostForBurst = true;
                    releaseClaimLocked();
                    Listener l = listener;
                    if (l != null) l.onFocusLost();
                    break;
            }
            Log.i(TAG, "audio focus change=" + change + " gain=" + focusGain
                    + " granted=" + focusGranted + " generation=" + generation);
        }
    }

    int outputLatencyMs() {
        return latencyMs;
    }

    synchronized void listen(Listener l) {
        listener = l;
        if (l != null && trackWantsFocus && focusLostForBurst) l.onFocusLost();
    }

    synchronized void left() {
        away = true;
        askAgain = false;
    }

    synchronized void returned() {
        if (away) askAgain = trackWantsFocus && focusLostForBurst;
        away = false;
    }

    private void askAgainIfHeard(byte[] pcm, int length, int bits) {
        if (!sounds(pcm, length, bits)) return;
        synchronized (this) {
            if (!askAgain) return;
            askAgain = false;
            requestFocus();
        }
    }

    static boolean sounds(byte[] pcm, int length, int bits) {
        ByteBuffer b = ByteBuffer.wrap(pcm, 0, length).order(ByteOrder.LITTLE_ENDIAN);
        while (b.hasRemaining())
            if (bits == 32 ? Math.abs(b.getFloat()) > 1f / 32768 : Math.abs(b.getShort()) > 1) return true;
        return false;
    }

    boolean playing() {
        return trackWantsFocus && !focusLostForBurst;
    }

    private void setPlaying(boolean on) {
        if (trackWantsFocus == on) return;
        if (on) focusLostForBurst = false;
        askAgain = false;
        trackWantsFocus = on;
        Listener l = listener;
        if (l != null) l.onPlaying();
    }

    void reconnect() {
        HostSocket s;
        synchronized (this) { s = socket; }
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
    }

    private AudioDeviceInfo headset;
    private AudioTrack active;

    void devicesChanged(Context context) {
        if (!running) return;
        AudioDeviceInfo device = GamepadAudio.headset(context);
        synchronized (this) {
            if (!running) return;
            headset = device;
            if (active != null) route();
        }
    }

    private void route() {
        AudioDeviceInfo previous = active.getPreferredDevice();
        if (previous != null) {
            if (headset != null && previous.getId() == headset.getId()) return;
            if (!prefer(null)) {
                try { socket.close(); } catch (IOException ignored) { }
                return;
            }
        }
        if (headset != null) prefer(headset);
    }

    private boolean prefer(AudioDeviceInfo device) {
        try {
            return active.setPreferredDevice(device);
        } catch (SecurityException | IllegalArgumentException | IllegalStateException | UnsupportedOperationException e) {
            return false;
        }
    }

    private boolean systemAudioEffects() {
        return app != null && Device.current(app) == Device.PHONE
                && app.getSharedPreferences("panel", 0)
                .getBoolean(MainActivity.AUDIO_EFFECTS, false);
    }

    static File socketPath(android.content.Context c) {
        return new File(Kernel.home(c), "audio.sock");
    }

    synchronized void start(android.content.Context app, File path) {
        if (!running || started || path == null) return;
        this.app = app == null ? null : app.getApplicationContext();
        this.path = path;
        if (this.app != null) {
            audioManager = (android.media.AudioManager) this.app.getSystemService(android.content.Context.AUDIO_SERVICE);
        }
        if (audioManager == null) {
            setFocusGainLocked(1f);
        }
        started = true;
        thread = new Thread(this::run, "audio-link");
        thread.start();
    }

    private android.media.AudioFocusRequest buildFocusRequest(int generation) {
        android.media.AudioAttributes attrs = new android.media.AudioAttributes.Builder()
                .setUsage(android.media.AudioAttributes.USAGE_MEDIA)
                .setContentType(android.media.AudioAttributes.CONTENT_TYPE_MUSIC)
                .build();
        return new android.media.AudioFocusRequest.Builder(android.media.AudioManager.AUDIOFOCUS_GAIN)
                .setAudioAttributes(attrs)
                .setOnAudioFocusChangeListener(change -> onFocusChange(generation, change))
                .setWillPauseWhenDucked(true)
                .setAcceptsDelayedFocusGain(true)
                .build();
    }

    private void requestFocus() {
        if (audioManager == null) return;
        synchronized (this) {
            if (!running || focus != null) return;
            focusLostForBurst = false;
            int generation = ++focusGeneration;
            FocusClaim claim = new FocusClaim(buildFocusRequest(generation), generation);
            focus = claim;
            int r;
            try {
                r = audioManager.requestAudioFocus(claim.request);
            } catch (RuntimeException e) {
                Log.w(TAG, "audio focus request failed", e);
                r = android.media.AudioManager.AUDIOFOCUS_REQUEST_FAILED;
            }
            boolean granted = r == android.media.AudioManager.AUDIOFOCUS_REQUEST_GRANTED;
            boolean delayed = r == android.media.AudioManager.AUDIOFOCUS_REQUEST_DELAYED;
            focusGranted = granted;
            focusPending = delayed;
            setFocusGainLocked(granted ? 1f : 0f);
            long retryAt = (!granted && !delayed)
                    ? android.os.SystemClock.elapsedRealtime() + FOCUS_RETRY_MS : 0;
            if (!granted && !delayed) {
                releaseClaimLocked();
                nextFocusRetryMs = retryAt;
            } else {
                nextFocusRetryMs = 0;
            }
            Log.i(TAG, "audio focus request=" + r + " granted=" + granted
                    + " pending=" + delayed + " gain=" + focusGain + " generation=" + generation);
            if ((granted || delayed) && !running) abandonFocus();
        }
    }

    private void retryFocusIfNeeded() {
        if (audioManager == null) return;
        synchronized (this) {
            if (!running || !trackWantsFocus || focus != null || focusLostForBurst) return;
            if (nextFocusRetryMs == 0 || android.os.SystemClock.elapsedRealtime() < nextFocusRetryMs) return;
        }
        requestFocus();
    }

    private void setFocusGainLocked(float gain) {
        focusGain = gain;
        focusGainSeq++;
    }

    boolean applyFocusGain(AudioTrack track) {
        synchronized (this) {
            float gain = focusGain;
            int seq = focusGainSeq;
            if (seq == appliedGainSeq && gain == appliedGain) return true;
            try {
                int rc = track.setVolume(gain);
                if (isVolumeTrackLost(rc)) {
                    Log.w(TAG, "AudioTrack.setVolume failed: " + rc + "; reconnecting");
                    return false;
                }
                if (rc == AudioTrack.SUCCESS) {
                    appliedGain = gain;
                    appliedGainSeq = seq;
                } else {
                    appliedGain = -1f;
                    appliedGainSeq = -1;
                }
                return true;
            } catch (IllegalStateException e) {
                Log.w(TAG, "AudioTrack.setVolume invalid state; reconnecting", e);
                return false;
            }
        }
    }

    private void releaseClaimLocked() {
        FocusClaim claim = focus;
        if (claim != null) {
            claim.abandoned = true;
            focus = null;
        }
        focusGranted = false;
        focusPending = false;
        setFocusGainLocked(0f);
        appliedGain = -1f;
        appliedGainSeq = -1;
        if (active != null) {
            try {
                active.setVolume(0f);
            } catch (IllegalStateException ignored) { }
        }
        if (claim != null) {
            try {
                audioManager.abandonAudioFocusRequest(claim.request);
            } catch (RuntimeException e) {
                Log.w(TAG, "audio focus abandon failed", e);
            }
        }
    }

    private void abandonFocus() {
        if (audioManager == null) return;
        synchronized (this) {
            releaseClaimLocked();
            nextFocusRetryMs = 0;
        }
    }

    void stop() {
        HostSocket s;
        Thread t;
        synchronized (this) {
            running = false;
            s = socket;
            t = thread;
        }
        latencyMs = 0;
        if (s != null) {
            try { s.close(); } catch (IOException ignored) { }
        }
        if (t != null) t.interrupt();
    }

    private static void raiseAudioPriority() {
        try {
            Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO);
        } catch (SecurityException | IllegalArgumentException e) {
            try {
                Process.setThreadPriority(Process.THREAD_PRIORITY_AUDIO);
            } catch (SecurityException | IllegalArgumentException ignored) {
            }
        }
    }

    private final android.content.BroadcastReceiver noisy = new android.content.BroadcastReceiver() {
        @Override
        public void onReceive(Context c, android.content.Intent intent) {
            if (!playing()) return;
            File panel = PanelLink.socketPath(app);
            new Thread(() -> {
                try {
                    PanelLink.tap(panel, PanelLink.USAGE_PAUSE);
                } catch (IOException e) {
                    Log.w(TAG, "iOS was not paused", e);
                }
            }, "audio-noisy").start();
        }
    };

    private void run() {
        boolean pauses = app != null && Device.current(app).ios();
        if (pauses) {
            android.content.IntentFilter filter = new android.content.IntentFilter(
                    android.media.AudioManager.ACTION_AUDIO_BECOMING_NOISY);
            if (Build.VERSION.SDK_INT >= 33) app.registerReceiver(noisy, filter, Context.RECEIVER_NOT_EXPORTED);
            else app.registerReceiver(noisy, filter);
        }
        try {
            relay();
        } finally {
            if (pauses) app.unregisterReceiver(noisy);
        }
    }

    private void relay() {
        raiseAudioPriority();
        byte[] header = new byte[16];
        AudioTimestamp ts = new AudioTimestamp();
        AudioReconnectPolicy reconnect = new AudioReconnectPolicy();
        while (running) {
            AudioTrack track = null;
            try (HostSocket s = HostSocket.connect(path)) {
                synchronized (this) {
                    if (!running) break;
                    socket = s;
                }
                DataInputStream in = new DataInputStream(s.getInputStream());
                in.readFully(header);
                ByteBuffer h = ByteBuffer.wrap(header).order(ByteOrder.LITTLE_ENDIAN);
                int magic = h.getInt(), rate = h.getInt(), channels = h.getInt(), bits = h.getInt();
                if (magic != FORMAT || (bits != 16 && bits != 32) || channels < 1 || channels > 2 || rate < 8000 || rate > 192000)
                    throw new IOException("unexpected format");
                int encoding = bits == 32 ? AudioFormat.ENCODING_PCM_FLOAT : AudioFormat.ENCODING_PCM_16BIT;
                int frame = channels * (bits / 8);
                int mask = channels == 1 ? AudioFormat.CHANNEL_OUT_MONO : AudioFormat.CHANNEL_OUT_STEREO;
                int minBytes = AudioTrack.getMinBufferSize(rate, mask, encoding);
                if (minBytes <= 0) throw new IOException("AudioTrack.getMinBufferSize: " + minBytes);
                int bufBytes = Math.max(minBytes, rate * BUFFER_MS / 1000 * frame);
                bufBytes += (frame - bufBytes % frame) % frame;
                AudioTrack.Builder builder = new AudioTrack.Builder()
                        .setAudioAttributes(new AudioAttributes.Builder()
                                .setUsage(AudioAttributes.USAGE_MEDIA)
                                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
                        .setAudioFormat(new AudioFormat.Builder()
                                .setSampleRate(rate).setChannelMask(mask)
                                .setEncoding(encoding).build())
                        .setBufferSizeInBytes(bufBytes)
                        .setTransferMode(AudioTrack.MODE_STREAM);
                if (!systemAudioEffects()) {
                    builder.setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY);
                }
                track = builder.build();
                synchronized (this) {
                    if (!running) break;
                    appliedGain = -1f;
                    appliedGainSeq = -1;
                    active = track;
                    route();
                }
                int bufFrames = Math.max(1, track.getBufferSizeInFrames());
                int target = Math.min(rate * TARGET_MS / 1000, Math.max(1, bufFrames / 2));
                int holdChunkFrames = Math.min(target, Math.max(1, rate * AudioIdlePolicy.HOLD_CHUNK_MS / 1000));
                int holdKeepFrames = Math.min(target, Math.max(holdChunkFrames, rate * AudioIdlePolicy.HOLD_KEEP_MS / 1000));
                if (Build.VERSION.SDK_INT >= 31) track.setStartThresholdInFrames(target);
                reconnect.onSessionReady();
                int maxLagBytes = Math.max(bufBytes, rate * MAX_LAG_MS / 1000 * frame);
                int keepBytes = (target + rate * 15 / 1000) * frame;
                byte[] buf = new byte[Math.max(frame, rate / 100 * frame)];
                byte[] cushion = new byte[target * frame];
                ByteBuffer pcm = ByteBuffer.allocateDirect(Math.max(buf.length, cushion.length));
                AudioCatchUp catchUp = new AudioCatchUp(rate, channels, bits, buf);
                int carry = 0;
                float level = 0;
                long written = 0;
                long played = 0;
                long realEndFrame = 0;
                int lastHead = 0;
                int playing = rate;
                boolean rateAdjustable = true;
                boolean trackActive = false;
                long drainDeadline = 0;
                int halLatencyMs = DEFAULT_HAL_MS;
                AudioIdlePolicy idlePolicy = new AudioIdlePolicy();
                while (running) {
                    if (trackActive) retryFocusIfNeeded();
                    if (!applyFocusGain(track)) break;
                    int joined = 0;
                    if (trackActive && carry == 0) {
                        int avail = in.available();
                        int head = track.getPlaybackHeadPosition();
                        int delta = head - lastHead;
                        if (delta > 0) {
                            played += delta;
                            lastHead = head;
                        }
                        long aheadFrames = written - played;
                        long totalLagBytes = Math.max(0L, aheadFrames) * frame + avail;
                        if (totalLagBytes > maxLagBytes && avail >= frame) {
                            joined = catchUp.readJoin(in, avail, totalLagBytes - keepBytes);
                        }
                    }
                    int n = joined;
                    if (n == 0) {
                        try {
                            n = in.read(buf, carry, buf.length - carry);
                        } catch (SocketTimeoutException e) {
                            n = 0;
                        }
                    }
                    if (n <= 0) {
                        if (trackActive && running) {
                            if (Build.VERSION.SDK_INT < 31 && written < bufFrames) {
                                while (written < bufFrames) {
                                    int pad = (int) Math.min(target, bufFrames - written);
                                    writeFully(track, pcm, cushion, pad * frame);
                                    written += pad;
                                }
                            }
                            long now = android.os.SystemClock.uptimeMillis();
                            if (drainDeadline == 0) drainDeadline = now + MAX_SYNC_MS;
                            int delta = track.getPlaybackHeadPosition() - lastHead;
                            if (delta > 0) {
                                played += delta;
                                lastHead += delta;
                            }
                            long remainingReal = realEndFrame - played;
                            if (AudioIdlePolicy.isRealAudioRemaining(realEndFrame, played) && now < drainDeadline) {
                                int waitMs = (int) Math.min(IDLE_MS, (remainingReal * 1000 + rate - 1) / rate);
                                if (n < 0) {
                                    try {
                                        Thread.sleep(waitMs);
                                    } catch (InterruptedException stop) {
                                        return;
                                    }
                                } else {
                                    s.setSoTimeout(waitMs);
                                }
                                continue;
                            }
                            boolean realAudioTimedOut = AudioIdlePolicy.isRealAudioRemaining(realEndFrame, played);
                            latencyMs = 0;
                            if (n == 0 && running && !realAudioTimedOut) {
                                idlePolicy.beginHold(now);
                                if (idlePolicy.shouldKeepHolding(now)) {
                                    long aheadFrames = written - played;
                                    int pad = AudioIdlePolicy.silencePadFrames(aheadFrames, holdKeepFrames);
                                    if (pad > 0) {
                                        writeFully(track, pcm, cushion, pad * frame);
                                        written += pad;
                                    }
                                    s.setSoTimeout(idlePolicy.nextWaitMs(now, AudioIdlePolicy.HOLD_CHUNK_MS));
                                    continue;
                                }
                            }
                            track.stop();
                            if (rateAdjustable && playing != rate) {
                                track.setPlaybackRate(rate);
                                playing = rate;
                            }
                            idlePolicy.onStopped(now);
                            trackActive = false;
                            drainDeadline = 0;
                            latencyMs = 0;
                            written = 0;
                            played = 0;
                            realEndFrame = 0;
                            s.setSoTimeout(0);
                            setPlaying(false);
                            abandonFocus();
                        }
                        if (n < 0) break;
                        continue;
                    }
                    int total = carry + n;
                    int usable = total - (total % frame);
                    int rem = total - usable;
                    if (usable == 0) {
                        carry = rem;
                        continue;
                    }
                    long realNow = android.os.SystemClock.uptimeMillis();
                    boolean wasHolding = idlePolicy.isHolding();
                    idlePolicy.onRealAudio(realNow);
                    if (drainDeadline != 0 || wasHolding) {
                        drainDeadline = 0;
                        if (trackActive) s.setSoTimeout(IDLE_MS);
                    }
                    if (!trackActive) {
                        setPlaying(true);
                        requestFocus();
                        if (!applyFocusGain(track)) break;
                        lastHead = track.getPlaybackHeadPosition();
                        written = 0;
                        played = 0;
                        realEndFrame = 0;
                        int cw = writeFully(track, pcm, cushion, cushion.length);
                        written += cw / frame;
                        latencyMs = clampSyncMs(halLatencyMs + target * 1000 / rate);
                        track.play();
                        trackActive = true;
                        if (!applyFocusGain(track)) break;
                        int w = writeFully(track, pcm, buf, usable);
                        written += w / frame;
                        realEndFrame = written;
                        level = target;
                        latencyMs = clampSyncMs(halLatencyMs + (int) (written * 1000L / rate));
                        s.setSoTimeout(IDLE_MS);
                    } else {
                        if (askAgain) askAgainIfHeard(buf, usable, bits);
                        int head = track.getPlaybackHeadPosition();
                        int delta = head - lastHead;
                        if (delta > 0) {
                            played += delta;
                            lastHead = head;
                        }
                        long ahead = written - played;
                        if (joined != 0) catchUp.blend(joined, ahead <= 0);
                        if (ahead <= 0) {
                            int cw = writeFully(track, pcm, cushion, cushion.length);
                            written += cw / frame;
                            ahead = cw / frame;
                            level = target;
                        }
                        if (rateAdjustable) {
                            level += (ahead - level) / 50f;
                            float off = Math.max(-1f, Math.min(1f, (level - target) / target));
                            int now = rate + Math.round(off * 10) * rate / 2000;
                            if (now != playing) {
                                if (track.setPlaybackRate(now) == AudioTrack.SUCCESS) {
                                    playing = now;
                                } else {
                                    rateAdjustable = false;
                                    playing = rate;
                                }
                            }
                        }
                        int w = writeFully(track, pcm, buf, usable);
                        written += w / frame;
                        realEndFrame = written;
                        long queuedFrames = Math.max(0L, written - played);
                        int queuedMs = (int) (queuedFrames * 1000L / rate);
                        int measured = measureLatencyMs(track, ts, written, rate, queuedMs);
                        if (measured >= 0) {
                            halLatencyMs = Math.max(0, Math.min(MAX_SYNC_MS, measured - queuedMs));
                            latencyMs = clampSyncMs(measured);
                        } else {
                            latencyMs = clampSyncMs(halLatencyMs + queuedMs);
                        }
                    }
                    if (rem > 0) System.arraycopy(buf, usable, buf, 0, rem);
                    carry = rem;
                }
            } catch (IOException | RuntimeException e) {
                if (running) {
                    AudioReconnectPolicy.LogLevel level = reconnect.recordFailure();
                    if (level == AudioReconnectPolicy.LogLevel.FULL) {
                        Log.d(TAG, "audio link reconnect", e);
                    } else if (level == AudioReconnectPolicy.LogLevel.SUMMARY) {
                        Log.d(TAG, "audio link reconnect (" + reconnect.failureCount() + "): " + e.getMessage());
                    }
                }
            } finally {
                latencyMs = 0;
                synchronized (this) {
                    socket = null;
                    active = null;
                }
                if (track != null) track.release();
                setPlaying(false);
                abandonFocus();
            }
            try {
                Thread.sleep(reconnect.nextDelayMs());
            } catch (InterruptedException e) {
                return;
            }
        }
    }

    private static int writeFully(AudioTrack track, ByteBuffer pcm, byte[] samples, int length) throws IOException {
        pcm.clear();
        pcm.put(samples, 0, length);
        pcm.flip();
        while (pcm.hasRemaining()) {
            int n = track.write(pcm, pcm.remaining(), AudioTrack.WRITE_BLOCKING);
            if (n <= 0) throw new IOException("AudioTrack write: " + n);
        }
        return length;
    }

    private static int measureLatencyMs(AudioTrack track, AudioTimestamp ts, long written, int rate, int queuedMs) {
        if (!track.getTimestamp(ts)) return -1;
        if (ts.framePosition < 0 || ts.framePosition > written) return -1;
        long nowNs = System.nanoTime();
        long presentNs = ts.nanoTime + (written - ts.framePosition) * 1_000_000_000L / rate;
        long delayMs = (presentNs - nowNs) / 1_000_000L;
        if (delayMs < queuedMs - 20 || delayMs > MAX_SYNC_MS * 2L) return -1;
        return (int) Math.max(0L, delayMs);
    }

    static boolean isVolumeTrackLost(int status) {
        return status == AudioTrack.ERROR_INVALID_OPERATION || status == AudioTrack.ERROR_DEAD_OBJECT;
    }

    private static int clampSyncMs(int ms) {
        return Math.max(0, Math.min(MAX_SYNC_MS, ms));
    }
}
