package org.shatter.link;

import android.app.*;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.*;
import android.media.projection.*;
import android.os.*;
import java.io.IOException;
import java.nio.ByteBuffer;

public final class LinkService extends Service {
    static { System.loadLibrary("link"); }
    static volatile String status = "Stopped";
    static volatile boolean active;
    static volatile String sharing = "", listening = "", sendName = "", playName = "";
    private volatile boolean running;
    private MediaProjection projection;
    static byte[] crypt(int op, byte[] key, byte[] iv, byte[] input) throws java.security.GeneralSecurityException {
        return LinkCrypto.apply(op,key,iv,input);
    }
    static native String browse() throws IOException;
    private static final ThreadLocal<javax.crypto.Mac> currentMac = new ThreadLocal<>();
    private static final ThreadLocal<byte[]> currentKey = new ThreadLocal<>();
    static byte[] authenticate(byte[] key, byte[] bytes) throws java.security.GeneralSecurityException {
        var mac = currentMac.get();
        if (mac == null || !java.util.Arrays.equals(currentKey.get(), key)) {
            mac = javax.crypto.Mac.getInstance("HmacSHA256");
            mac.init(new javax.crypto.spec.SecretKeySpec(key, "HmacSHA256"));
            currentMac.set(mac);
            currentKey.set(key);
        }
        return mac.doFinal(bytes);
    }
    private static native String state(long socket);
    private static native long open(String name, String code, boolean encrypted) throws IOException;
    private static native int transfer(long socket, ByteBuffer pcm, int bytes);
    private static native void close(long socket);
    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if ("stop".equals(intent.getAction())) { stopSelf(); return START_NOT_STICKY; }
        if (running) return START_NOT_STICKY;
        String send = intent.getStringExtra("send"), receive = intent.getStringExtra("receive");
        boolean encrypt = intent.getBooleanExtra("encrypt",false);
        String code = intent.getStringExtra("code");
        getSystemService(NotificationManager.class).createNotificationChannel(
            new NotificationChannel("link", "Device link", NotificationManager.IMPORTANCE_LOW));
        var stop = PendingIntent.getService(this, 1, new Intent(this, LinkService.class).setAction("stop"),
                                            PendingIntent.FLAG_IMMUTABLE);
        var notification = new Notification.Builder(this, "link")
            .setSmallIcon(android.R.drawable.ic_media_play).setContentTitle("Shatter Link")
            .setContentText(send != null ? "Sharing " + send : "Receiving playback")
            .addAction(new Notification.Action.Builder(null, "Stop", stop).build()).setOngoing(true).build();
        int type = (send != null ? ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PROJECTION : 0)
                 | (receive != null ? ServiceInfo.FOREGROUND_SERVICE_TYPE_MEDIA_PLAYBACK : 0);
        startForeground(1, notification, type);
        sendName = send == null ? "" : send;
        playName = receive == null ? "" : receive.split("@",2)[0];
        status = "";
        sharing = send == null ? "" : "Pairing";
        listening = receive == null ? "" : "Pairing";
        running = active = true;
        try {
            if (send != null) {
                Intent token = intent.getParcelableExtra("token");
                projection = getSystemService(MediaProjectionManager.class)
                    .getMediaProjection(Activity.RESULT_OK, token);
                projection.registerCallback(new MediaProjection.Callback() {
                    @Override public void onStop() { if (running) stopSelf(); }
                }, new Handler(getMainLooper()));
                var capture = new AudioPlaybackCaptureConfiguration.Builder(projection)
                    .addMatchingUsage(AudioAttributes.USAGE_MEDIA)
                    .addMatchingUsage(AudioAttributes.USAGE_GAME)
                    .addMatchingUsage(AudioAttributes.USAGE_UNKNOWN)
                    .excludeUid(android.os.Process.myUid()).build();
                new Thread(() -> stream(send, "", capture, encrypt), "ShatterSend").start();
            }
            if (receive != null)
                new Thread(() -> stream(receive, code, null, false), "ShatterReceive").start();
        } catch (RuntimeException e) { fail(e); }
        return START_NOT_STICKY;
    }

    private void stream(String name, String code, AudioPlaybackCaptureConfiguration capture, boolean encrypt) {
        boolean send = capture != null;
        long socket = 0;
        AudioRecord record = null;
        AudioTrack track = null;
        try {
            socket = open(name, code, encrypt);
            while (running) {
                String message = state(socket);
                if (send) sharing = message;
                else listening = message;
                if (message.startsWith("Paired")) break;
                if (!message.startsWith("Code ") && !message.equals("Pairing") &&
                    !message.startsWith("Finding") && !message.startsWith("LAN unavailable"))
                    throw new IOException(message);
                Thread.sleep(100);
            }
            if (!running) return;
            var pcm = ByteBuffer.allocateDirect(1024);
            int mask = send ? AudioFormat.CHANNEL_IN_STEREO : AudioFormat.CHANNEL_OUT_STEREO;
            var format = new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(48000).setChannelMask(mask).build();
            if (send) {
                record = new AudioRecord.Builder().setAudioFormat(format)
                    .setAudioPlaybackCaptureConfig(capture).build();
                record.startRecording();
                while (running) {
                    int bytes = record.read(pcm, 960);
                    if (bytes <= 0 || transfer(socket, pcm, bytes) < 0)
                        throw new IOException("Playback capture or send failed");
                }
            } else {
                track = new AudioTrack.Builder().setAudioFormat(format)
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setAllowedCapturePolicy(AudioAttributes.ALLOW_CAPTURE_BY_NONE).build())
                    .setBufferSizeInBytes(Math.max(7680, AudioTrack.getMinBufferSize(48000, mask,
                        AudioFormat.ENCODING_PCM_16BIT))).build();
                track.play();
                while (running) {
                    pcm.clear();
                    int bytes = transfer(socket, pcm, 0);
                    if (bytes < 0 || (bytes > 0 && track.write(pcm, bytes, AudioTrack.WRITE_BLOCKING) != bytes))
                        throw new IOException("Playback failed");
                }
            }
        } catch (Exception e) { fail(e); }
        finally {
            if (record != null) record.release();
            if (track != null) track.release();
            if (socket != 0) close(socket);
        }
    }

    private void fail(Exception e) {
        if (!running) return;
        status = "Error · " + e.getMessage();
        stopSelf();
    }
    @Override public void onDestroy() {
        running = active = false;
        sharing = listening = "";
        if (projection != null) projection.stop();
        if (!status.startsWith("Error")) status = "Stopped";
        super.onDestroy();
    }
}
