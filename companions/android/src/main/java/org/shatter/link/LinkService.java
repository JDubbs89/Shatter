package org.shatter.link;

import android.app.*;
import android.content.Intent;
import android.content.pm.ServiceInfo;
import android.media.*;
import android.media.projection.*;
import android.os.*;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.concurrent.atomic.AtomicInteger;

public final class LinkService extends Service {
    static { System.loadLibrary("link"); }
    static volatile String status = "Stopped";
    static volatile boolean active;
    static volatile String sharing = "", listening = "", sendName = "", playName = "";
    static volatile String muteNote = "";
    // Highest sample since the interface last looked. Reading takes the value.
    private static final AtomicInteger sentPeak = new AtomicInteger(), playedPeak = new AtomicInteger();
    static float takeSentPeak() { return sentPeak.getAndSet(0) / 32768f; }
    static float takePlayedPeak() { return playedPeak.getAndSet(0) / 32768f; }
    private static int measure(ByteBuffer pcm, int bytes, AtomicInteger meter) {
        int peak = 0;
        for (int i = 0; i + 1 < bytes; i += 2) peak = Math.max(peak, Math.abs((int)pcm.getShort(i)));
        meter.accumulateAndGet(peak, Math::max);
        return peak;
    }
    private volatile boolean running;
    private MediaProjection projection;
    private final java.util.List<android.net.wifi.WifiManager.WifiLock> radio = new java.util.ArrayList<>();
    private PowerManager.WakeLock awake;

    /** Power saving delays packets by 100 ms or more and stops the link with the screen off. */
    @SuppressWarnings("deprecation")
    private void stayAwake() {
        var wifi = getSystemService(android.net.wifi.WifiManager.class);
        // Low latency applies with the app on screen. High performance also covers screen off before Android 14.
        for (int mode : new int[]{android.net.wifi.WifiManager.WIFI_MODE_FULL_LOW_LATENCY,
                                  android.net.wifi.WifiManager.WIFI_MODE_FULL_HIGH_PERF}) {
            var lock = wifi.createWifiLock(mode, "shatter:link" + mode);
            lock.acquire();
            radio.add(lock);
        }
        awake = getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK, "shatter:link");
        awake.acquire();
    }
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
    static volatile String invitation = "";
    private static native String offer(long socket);
    private static native String state(long socket);
    private static native long open(String name, String code, boolean encrypted, String saved,
                                    String self, String device) throws IOException;
    /** The line to keep for a paired link, or an empty string while there is none. */
    private static native String saved(long socket);
    /** The identifier of a saved line, or an empty string if it is not valid. */
    static native String savedId(String line);
    // Presence of saved devices. Poll returns "online ID" and "call ID" lines.
    static native long openDirectory(String lines);
    static native String pollDirectory(long directory);
    static native void closeDirectory(long directory);
    private static native int transfer(long socket, ByteBuffer pcm, int bytes);
    private static native void close(long socket);
    @Override public IBinder onBind(Intent intent) { return null; }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if ("stop".equals(intent.getAction())) { stopSelf(); return START_NOT_STICKY; }
        if (running) return START_NOT_STICKY;
        String send = intent.getStringExtra("send"), receive = intent.getStringExtra("receive");
        // Lines from an earlier pairing reopen a channel without a code.
        String savedSend = intent.getStringExtra("savedSend"), savedReceive = intent.getStringExtra("savedReceive");
        boolean encrypt = intent.getBooleanExtra("encrypt",false);
        // Muting media would also silence a mix this phone is playing.
        boolean quiet = intent.getBooleanExtra("quiet",false) && receive == null;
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
        status = muteNote = "";
        sentPeak.set(0);
        playedPeak.set(0);
        LocalMute.recover(this);
        sharing = send == null ? "" : "Pairing";
        listening = receive == null ? "" : "Pairing";
        running = active = true;
        try {
            stayAwake();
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
                new Thread(() -> stream(send, "", savedSend, capture, encrypt, quiet), "ShatterSend").start();
            }
            if (receive != null)
                new Thread(() -> stream(receive, code, savedReceive, null, false, false), "ShatterReceive").start();
        } catch (RuntimeException e) { fail(e); }
        return START_NOT_STICKY;
    }

    private void stream(String name, String code, String saved, AudioPlaybackCaptureConfiguration capture,
                        boolean encrypt, boolean quiet) {
        boolean send = capture != null;
        android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_AUDIO);
        long socket = 0;
        AudioRecord record = null;
        AudioTrack track = null;
        LocalMute mute = quiet ? new LocalMute(this) : null;
        try {
            socket = open(name, code == null ? "" : code, encrypt, saved == null ? "" : saved,
                SavedLinks.self(this), SavedLinks.deviceName(this));
            if (send) invitation = offer(socket);
            while (running) {
                String message = state(socket);
                if (send) sharing = message;
                else listening = message;
                if (message.startsWith("Paired")) break;
                if (message.startsWith("Calling") || message.startsWith("Reconnecting")) { Thread.sleep(100); continue; }
                if (!message.startsWith("Code ") && !message.equals("Pairing") &&
                    !message.startsWith("Finding") && !message.startsWith("LAN unavailable"))
                    throw new IOException(message);
                Thread.sleep(100);
            }
            if (!running) return;
            boolean kept = false;
            long checked = 0;
            var pcm = ByteBuffer.allocateDirect(1024).order(ByteOrder.nativeOrder());
            int mask = send ? AudioFormat.CHANNEL_IN_STEREO : AudioFormat.CHANNEL_OUT_STEREO;
            var format = new AudioFormat.Builder().setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                .setSampleRate(48000).setChannelMask(mask).build();
            if (send) {
                record = new AudioRecord.Builder().setAudioFormat(format)
                    .setAudioPlaybackCaptureConfig(capture).build();
                record.startRecording();
                while (running) {
                    if (SystemClock.elapsedRealtime() - checked > 250) {
                        checked = SystemClock.elapsedRealtime();
                        sharing = state(socket);
                        kept = kept || keep(socket);
                    }
                    int bytes = record.read(pcm, 960);
                    if (bytes <= 0 || transfer(socket, pcm, bytes) < 0)
                        throw new IOException(bytes <= 0 ? "Playback capture failed" : state(socket));
                    int peak = measure(pcm, bytes, sentPeak);
                    String note = mute == null ? null : mute.update(peak, SystemClock.elapsedRealtime());
                    if (note != null) muteNote = note;
                }
            } else {
                track = new AudioTrack.Builder().setAudioFormat(format)
                    .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                        .setAllowedCapturePolicy(AudioAttributes.ALLOW_CAPTURE_BY_NONE).build())
                    .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                    .setBufferSizeInBytes(Math.max(15360, AudioTrack.getMinBufferSize(48000, mask,
                        AudioFormat.ENCODING_PCM_16BIT))).build();
                // The link has its own network buffer. Start small here and grow
                // only if this phone cannot keep up.
                int size = track.setBufferSizeInFrames(960), misses = 0;
                track.play();
                while (running) {
                    if (SystemClock.elapsedRealtime() - checked > 250) {
                        checked = SystemClock.elapsedRealtime();
                        listening = state(socket);
                        kept = kept || keep(socket);
                        int now = track.getUnderrunCount();
                        if (now > misses) size = track.setBufferSizeInFrames(size + 240);
                        misses = now;
                    }
                    pcm.clear();
                    int bytes = transfer(socket, pcm, 0);
                    if (bytes > 0) measure(pcm, bytes, playedPeak);
                    if (bytes < 0 || (bytes > 0 && track.write(pcm, bytes, AudioTrack.WRITE_BLOCKING) != bytes))
                        throw new IOException(bytes < 0 ? state(socket) : "Playback failed");
                }
            }
        } catch (Exception e) { fail(e); }
        finally {
            if (mute != null) mute.release();
            if (record != null) record.release();
            if (track != null) track.release();
            if (socket != 0) close(socket);
        }
    }

    private boolean keep(long socket) {
        String line = saved(socket);
        if (line.isEmpty()) return false;
        SavedLinks.put(this, line);
        return true;
    }

    private void fail(Exception e) {
        if (!running) return;
        if ("Stopped by the other device".equals(e.getMessage())) { stopSelf(); return; }
        status = "Error · " + e.getMessage();
        stopSelf();
    }
    @Override public void onDestroy() {
        running = active = false;
        invitation = sharing = listening = muteNote = "";
        if (projection != null) projection.stop();
        for (var lock : radio) if (lock.isHeld()) lock.release();
        radio.clear();
        if (awake != null && awake.isHeld()) awake.release();
        if (!status.startsWith("Error")) status = "Stopped";
        super.onDestroy();
    }
}
