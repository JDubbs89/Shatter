package org.shatter.link;

import android.content.Context;
import android.content.SharedPreferences;
import android.media.AudioManager;

/**
 * Silences this phone while its playback is sent. Android copies playback for
 * capture before applying the media volume, so the receiver keeps full level.
 *
 * Muting waits for audio, then checks that audio is still captured. A phone
 * that also silences the capture is unmuted again rather than sending nothing.
 */
final class LocalMute {
    private static final long SETTLE = 300, PROVE = 2000, POLL = 500;
    private final AudioManager audio;
    private final SharedPreferences saved;
    private boolean ours, proven, finished;
    private int failures;
    private long since, polled;

    LocalMute(Context context) {
        audio = context.getSystemService(AudioManager.class);
        saved = context.getSharedPreferences("mute", 0);
        finished = audio.isVolumeFixed();
    }

    /** Called for every captured block. Returns a note to show, or null if nothing changed. */
    String update(float peak, long now) {
        if (finished) return null;
        if (!ours) {
            if (peak <= 0 || now - polled < POLL) return null;
            polled = now;
            if (audio.isStreamMute(AudioManager.STREAM_MUSIC)) return null;
            if (!set(true)) { finished = true; return "This phone does not allow muting. Lower its volume instead."; }
            ours = true;
            proven = false;
            since = now;
            return "Phone muted. Full volume is still sent.";
        }
        if (!proven && now - since > SETTLE && peak > 0) proven = true;
        if (!proven && now - since > PROVE) {
            release();
            if (++failures < 2) return "";
            finished = true;
            return "Audio stopped when the phone was muted, so it stays audible.";
        }
        if (now - polled < POLL) return null;
        polled = now;
        if (audio.isStreamMute(AudioManager.STREAM_MUSIC)) return null;
        // The volume keys unmute. Leave that choice alone for this session.
        ours = false;
        finished = true;
        saved.edit().clear().commit();
        return "Phone unmuted with the volume keys.";
    }

    void release() {
        if (!ours) return;
        ours = false;
        if (audio.isStreamMute(AudioManager.STREAM_MUSIC)) set(false);
        saved.edit().clear().commit();
    }

    /** Undoes a mute left behind if Android killed the app during a session. */
    static void recover(Context context) {
        if (!context.getSharedPreferences("mute", 0).getBoolean("muted", false)) return;
        var mute = new LocalMute(context);
        mute.ours = true;
        mute.release();
    }

    private boolean set(boolean muted) {
        if (muted) saved.edit().putBoolean("muted", true).commit();
        try {
            audio.adjustStreamVolume(AudioManager.STREAM_MUSIC,
                muted ? AudioManager.ADJUST_MUTE : AudioManager.ADJUST_UNMUTE, 0);
        } catch (SecurityException e) { return false; }
        return audio.isStreamMute(AudioManager.STREAM_MUSIC) == muted;
    }
}
