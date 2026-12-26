// SPDX-License-Identifier: GPL-3.0-or-later

package dev.idroid.panel;

import android.content.Context;
import android.content.res.AssetFileDescriptor;
import android.media.AudioAttributes;
import android.media.AudioFormat;
import android.media.AudioTrack;
import android.media.MediaPlayer;

final class BootChime {
    private static final String ASSET = "boot_chime.mp3";

    static void play(Context context) {
        new Thread(() -> playNow(context.getApplicationContext())).start();
    }

    private static void playNow(Context context) {
        android.util.Log.i("iDroid", "boot chime");
        MediaPlayer player = assetPlayer(context);
        if (player != null) {
            try {
                player.prepare();
                player.start();
                android.util.Log.i("iDroid", "boot chime: mp3");
                int duration = player.getDuration();
                Thread.sleep(duration > 0 ? duration + 250 : 2000);
            } catch (Exception ignored) {
            } finally {
                player.release();
            }
            return;
        }
        synthesize();
    }

    private static MediaPlayer assetPlayer(Context context) {
        try {
            AssetFileDescriptor fd = context.getAssets().openFd(ASSET);
            MediaPlayer player = new MediaPlayer();
            player.setAudioAttributes(new AudioAttributes.Builder()
                    .setUsage(AudioAttributes.USAGE_MEDIA)
                    .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                    .build());
            player.setDataSource(fd.getFileDescriptor(), fd.getStartOffset(), fd.getLength());
            fd.close();
            return player;
        } catch (Exception ignored) {
            return null;
        }
    }

    private static void synthesize() {
        android.util.Log.i("iDroid", "boot chime: synth");
        final int rate = 44100;
        final int seconds = 2;
        short[] pcm = new short[rate * seconds];
        double[][] notes = {{523.25, 0.0}, {659.25, 0.0}, {783.99, 0.0}, {1046.5, 0.45}};
        for (int i = 0; i < pcm.length; i++) {
            double t = i / (double) rate;
            double v = 0;
            for (double[] note : notes) {
                double dt = t - note[1];
                if (dt < 0) continue;
                double env = Math.exp(-3.2 * dt);
                v += env * (Math.sin(2 * Math.PI * note[0] * dt)
                        + 0.4 * Math.sin(2 * Math.PI * note[0] * 2 * dt)
                        + 0.15 * Math.sin(2 * Math.PI * note[0] * 3 * dt));
            }
            pcm[i] = (short) Math.max(-32000, Math.min(32000, v * 8000));
        }
        AudioTrack track = new AudioTrack.Builder()
                .setAudioAttributes(new AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC)
                        .build())
                .setAudioFormat(new AudioFormat.Builder()
                        .setSampleRate(rate)
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .build())
                .setBufferSizeInBytes(pcm.length * 2)
                .setTransferMode(AudioTrack.MODE_STATIC)
                .build();
        track.write(pcm, 0, pcm.length);
        track.play();
        try {
            Thread.sleep(seconds * 1000L + 250);
        } catch (InterruptedException ignored) {
        }
        track.release();
    }
}
