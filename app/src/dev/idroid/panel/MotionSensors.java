// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener;
import android.hardware.SensorManager;
import android.hardware.display.DisplayManager;
import android.os.Build;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import android.view.Display;
import android.view.Surface;
import android.view.WindowManager;














final class MotionSensors implements SensorEventListener {
    static final int ACCELEROMETER = 1, GYRO = 2, MAGNETOMETER = 3, DEVICE_MOTION = 4, ORIENTATION = 5;
    
    private static final int FASTEST_US = 5000;
    private static final float G = SensorManager.GRAVITY_EARTH;

    private final Context context;
    private final SensorManager manager;
    private final DisplayManager displayManager;
    private final PanelLink link;
    private final Sensor[] sensors = new Sensor[4];
    private final int[] micros = new int[6];  
    private final HandlerThread thread = new HandlerThread("motion-sensors");
    private final Handler handler;
    private final DisplayManager.DisplayListener displayListener;
    
    private int cachedPortraitRotation = Surface.ROTATION_0;

    MotionSensors(Context context, PanelLink link) {
        this.context = context;
        this.link = link;
        manager = (SensorManager) context.getSystemService(Context.SENSOR_SERVICE);
        displayManager = (DisplayManager) context.getSystemService(Context.DISPLAY_SERVICE);
        sensors[ACCELEROMETER] = manager.getDefaultSensor(Sensor.TYPE_ACCELEROMETER);
        sensors[GYRO] = first(Sensor.TYPE_GYROSCOPE_UNCALIBRATED, Sensor.TYPE_GYROSCOPE);
        sensors[MAGNETOMETER] = first(Sensor.TYPE_MAGNETIC_FIELD_UNCALIBRATED, Sensor.TYPE_MAGNETIC_FIELD);
        rotation = manager.getDefaultSensor(Sensor.TYPE_GAME_ROTATION_VECTOR);
        rate = manager.getDefaultSensor(Sensor.TYPE_GYROSCOPE);
        userAcceleration = manager.getDefaultSensor(Sensor.TYPE_LINEAR_ACCELERATION);
        gravity = sensors[ACCELEROMETER];
        thread.start();
        handler = new Handler(thread.getLooper());
        displayListener = new DisplayManager.DisplayListener() {
            @Override public void onDisplayAdded(int id) { cachedPortraitRotation = readPortraitSensorRotation(); }
            @Override public void onDisplayRemoved(int id) { cachedPortraitRotation = readPortraitSensorRotation(); }
            @Override public void onDisplayChanged(int id) { cachedPortraitRotation = readPortraitSensorRotation(); }
        };
        if (displayManager != null) displayManager.registerDisplayListener(displayListener, handler);
        handler.post(() -> cachedPortraitRotation = readPortraitSensorRotation());
    }

    private Sensor first(int type, int otherwise) {
        Sensor s = manager.getDefaultSensor(type);
        return s != null ? s : manager.getDefaultSensor(otherwise);
    }

    
    synchronized void rate(int sensor, int us) {
        if (sensor < 1 || sensor > 5 || micros[sensor] == us) return;
        if (us != 0) refreshDisplayRotation();
        if (sensor == DEVICE_MOTION) {
            if (rotation == null) return;
            if (micros[sensor] != 0) manager.unregisterListener(motion);
            micros[sensor] = us;
            if (us == 0) return;
            int at = Math.max(us, FASTEST_US);
            manager.registerListener(motion, rotation, at, handler);
            if (rate != null) manager.registerListener(motion, rate, at, handler);
            if (userAcceleration != null) manager.registerListener(motion, userAcceleration, at, handler);
        } else if (sensor == ORIENTATION) {
            if (micros[sensor] != 0 && gravity != null) manager.unregisterListener(orientation, gravity);
            micros[sensor] = us;
            held = 0;
            flatOrientation = 0;
            if (us != 0) {
                if (gravity != null) manager.registerListener(orientation, gravity, Math.max(us, 50_000), handler);
                if (pendingResync && displayOrientation != 1) {
                    
                    
                    pendingResync = false;
                    pulseOrientation();
                } else {
                    
                    
                    int cur = effectiveOrientation();
                    held = cur;
                    link.sensor(System.nanoTime(), ORIENTATION, held, 0, 0);
                }
            }
        } else {
            if (sensors[sensor] == null) return;
            if (micros[sensor] != 0) manager.unregisterListener(this, sensors[sensor]);
            micros[sensor] = us;
            if (us != 0) manager.registerListener(this, sensors[sensor], Math.max(us, FASTEST_US), handler);
        }
    }

    
    void refreshDisplayRotation() {
        handler.post(() -> cachedPortraitRotation = readPortraitSensorRotation());
    }

    
    synchronized void off() {
        manager.unregisterListener(this);
        manager.unregisterListener(motion);
        manager.unregisterListener(orientation);
        handler.removeCallbacks(pulseFollowup);
        java.util.Arrays.fill(micros, 0);
        flatOrientation = 0;
        pendingResync = false;
        reportOrientation = false;
    }

    void quit() {
        off();
        if (displayManager != null) displayManager.unregisterDisplayListener(displayListener);
        thread.quitSafely();
    }

    static Display currentDisplay(Context context) {
        Display d = null;
        if (Build.VERSION.SDK_INT >= 30) {
            try {
                d = context.getDisplay();
            } catch (UnsupportedOperationException ignored) {
                
            }
        }
        if (d == null) {
            WindowManager wm = (WindowManager) context.getSystemService(Context.WINDOW_SERVICE);
            if (wm != null) d = wm.getDefaultDisplay();
        }
        return d;
    }

    





    private int readPortraitSensorRotation() {
        return portraitSensorRotation(currentDisplay(context));
    }

    static int portraitSensorRotation(Display display) {
        Display.Mode mode = display == null ? null : display.getMode();
        return mode == null ? Surface.ROTATION_0 :
                MotionAxes.portraitRotation(mode.getPhysicalWidth(), mode.getPhysicalHeight());
    }

    @Override
    public void onSensorChanged(SensorEvent e) {
        float[] v = e.values;
        
        
        long nanos = e.timestamp - (SystemClock.elapsedRealtimeNanos() - System.nanoTime());
        int rot = cachedPortraitRotation;
        float sx = MotionAxes.remapX(rot, v[0], v[1]);
        float sy = MotionAxes.remapY(rot, v[0], v[1]);
        Sensor s = e.sensor;
        if (s == sensors[ACCELEROMETER]) link.sensor(nanos, ACCELEROMETER, -sx / G, -sy / G, -v[2] / G);
        else if (s == sensors[GYRO]) link.sensor(nanos, GYRO, sx, sy, v[2]);
        else if (s == sensors[MAGNETOMETER]) link.sensor(nanos, MAGNETOMETER, sx, sy, v[2]);
    }

    @Override
    public void onAccuracyChanged(Sensor sensor, int accuracy) {
    }

    
    
    private final Sensor rotation, rate, userAcceleration;
    private final float[] lastRate = new float[3], lastAcceleration = new float[3];
    private long rateTime, accelerationTime;
    private final float[] quaternion = new float[4];
    private final float[] motionSample = new float[10];
    private final SensorEventListener motion = new SensorEventListener() {
        @Override
        public void onSensorChanged(SensorEvent e) {
            
            
            
            if (e.sensor == rate) {
                System.arraycopy(e.values, 0, lastRate, 0, 3);
                rateTime = e.timestamp;
                return;
            }
            if (e.sensor == userAcceleration) {
                
                for (int i = 0; i < 3; ++i) lastAcceleration[i] = -e.values[i] / G;
                accelerationTime = e.timestamp;
                return;
            }
            int rot = cachedPortraitRotation;
            SensorManager.getQuaternionFromVector(quaternion, e.values);  
            float[] m = motionSample;
            java.util.Arrays.fill(m, 0f);
            MotionAxes.remapQuaternion(rot, quaternion, m);
            if (Math.abs(e.timestamp - rateTime) < 100_000_000L) {
                m[4] = MotionAxes.remapX(rot, lastRate[0], lastRate[1]);
                m[5] = MotionAxes.remapY(rot, lastRate[0], lastRate[1]);
                m[6] = lastRate[2];
            }
            if (Math.abs(e.timestamp - accelerationTime) < 100_000_000L) {
                m[7] = MotionAxes.remapX(rot, lastAcceleration[0], lastAcceleration[1]);
                m[8] = MotionAxes.remapY(rot, lastAcceleration[0], lastAcceleration[1]);
                m[9] = lastAcceleration[2];
            }
            link.deviceMotion(e.timestamp - (SystemClock.elapsedRealtimeNanos() - System.nanoTime()), m);
        }

        @Override
        public void onAccuracyChanged(Sensor sensor, int accuracy) {
        }
    };

    void refreshOrientation() {
        handler.post(() -> {
            synchronized (MotionSensors.this) {
                if (gravity == null) {
                    if (micros[ORIENTATION] != 0) {
                        int cur = effectiveOrientation();
                        held = cur;
                        link.sensor(System.nanoTime(), ORIENTATION, cur, 0, 0);
                    }
                } else {
                    reportOrientation = true;
                }
            }
        });
    }

    
    
    
    
    
    
    private final Sensor gravity;
    private int displayOrientation = 1;  
    private int flatOrientation;         
    private int held;  
    private boolean reportOrientation;
    private boolean pendingResync;  
    private final Runnable pulseFollowup = this::completeOrientationPulse;

    private synchronized void completeOrientationPulse() {
        if (micros[ORIENTATION] == 0) return;
        
        
        
        int target = displayOrientation;
        held = target;
        link.sensor(System.nanoTime(), ORIENTATION, target, 0, 0);
    }

    private int effectiveOrientation() {
        return flatOrientation != 0 ? flatOrientation : displayOrientation;
    }

    
    synchronized void seedHostOrientation() {
        link.sensor(0, ORIENTATION, effectiveOrientation(), 0, 1);
    }

    
    synchronized void setDisplayQuarterTurns(int q) {
        int orient;
        switch (q & 3) {
            case 1:  orient = 3; break;  
            case 2:  orient = 2; break;  
            case 3:  orient = 4; break;  
            default: orient = 1; break;  
        }
        boolean changed = orient != displayOrientation;
        displayOrientation = orient;
        int cur = changed ? orient : effectiveOrientation();
        if (micros[ORIENTATION] != 0 && held != cur) {
            held = cur;
            link.sensor(System.nanoTime(), ORIENTATION, cur, 0, 0);
        } else {
            link.sensor(0, ORIENTATION, cur, 0, 1);
        }
    }

    





    synchronized void resyncOrientation() {
        if (displayOrientation == 1) return;
        if (micros[ORIENTATION] == 0) {
            pendingResync = true;
            return;
        }
        pendingResync = false;
        pulseOrientation();
    }

    private void pulseOrientation() {
        
        
        handler.removeCallbacks(pulseFollowup);
        link.sensor(0, ORIENTATION, displayOrientation, 0, 1);
        held = 1;
        link.sensor(System.nanoTime(), ORIENTATION, 1, 1, 0);
        handler.postDelayed(pulseFollowup, 200);
    }
    private final SensorEventListener orientation = new SensorEventListener() {
        @Override
        public void onSensorChanged(SensorEvent e) {
            
            
            int fromG = MotionAxes.fromGravity(e.values, G, cachedPortraitRotation,
                    flatOrientation != 0 ? flatOrientation : displayOrientation);
            int nextFlat = (fromG == 5 || fromG == 6) ? fromG : 0;
            synchronized (MotionSensors.this) {
                if (nextFlat == flatOrientation && !reportOrientation) return;
                boolean forced = reportOrientation;
                reportOrientation = false;
                flatOrientation = nextFlat;
                int cur = effectiveOrientation();
                if (micros[ORIENTATION] != 0 && (cur != held || forced)) {
                    held = cur;
                    long nanos = e.timestamp - (SystemClock.elapsedRealtimeNanos() - System.nanoTime());
                    link.sensor(nanos, ORIENTATION, cur, 0, 0);
                } else {
                    link.sensor(0, ORIENTATION, cur, 0, 1);
                }
            }
        }

        @Override
        public void onAccuracyChanged(Sensor sensor, int accuracy) {
        }
    };
}
