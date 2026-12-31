package org.shatter.link;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.res.ColorStateList;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.media.projection.MediaProjectionManager;
import android.os.Bundle;
import android.text.InputFilter;
import android.text.InputType;
import android.view.*;
import android.view.inputmethod.InputMethodManager;
import android.widget.*;

import static android.view.ViewGroup.LayoutParams.MATCH_PARENT;
import static android.view.ViewGroup.LayoutParams.WRAP_CONTENT;

public final class MainActivity extends Activity {
    private static final int BG = 0xff0d121b, PANEL = 0xff18212f, LINE = 0xff344154;
    private static final int WHITE = 0xfff1f5ff, MUTED = 0xffb0bfd2, SEND = 0xffffbd69,
        PLAY = 0xff60e4dc, BOTH = 0xffc7adff, ERROR = 0xffff979c;
    private static final int[] ACCENT = {SEND, PLAY, BOTH};
    private static final String[] ACTION = {"Start sharing", "Start listening", "Share and listen"};
    private final Button[] modes = new Button[3];
    private ScrollView scroll;
    private LinearLayout setup, sendPanel, playPanel, results, session;
    private TextView description, scanHint, error, status, pairing, outgoing, incoming, badge;
    private Button start, scan;
    private EditText channel, code;
    private Switch encrypt;
    private Intent pending;
    private int mode;
    private String selected;
    private boolean launching, scanning;
    private String lastStatus;

    private int dp(int n) { return Math.round(n * getResources().getDisplayMetrics().density); }

    private GradientDrawable box(int color, int radius, int border) {
        GradientDrawable drawable = new GradientDrawable();
        drawable.setColor(color);
        drawable.setCornerRadius(dp(radius));
        if (border != 0) drawable.setStroke(dp(1),border);
        return drawable;
    }

    private <T extends View> T add(LinearLayout parent, T view, int gap) {
        var params = new LinearLayout.LayoutParams(MATCH_PARENT, WRAP_CONTENT);
        params.topMargin = dp(gap);
        parent.addView(view,params);
        return view;
    }

    private LinearLayout column(LinearLayout parent, int gap, boolean card) {
        var layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        if (card) {
            layout.setPadding(dp(18),dp(18),dp(18),dp(18));
            layout.setBackground(box(PANEL,20,0));
        }
        return add(parent,layout,gap);
    }

    private TextView text(LinearLayout parent, String title, int size, int color, int gap) {
        TextView label = new TextView(this);
        label.setText(title);
        label.setTextSize(size);
        label.setTextColor(color);
        label.setLineSpacing(dp(2),1);
        if (size >= 18 || size <= 12) label.setTypeface(Typeface.create("sans-serif-medium",Typeface.NORMAL));
        if (size <= 12) label.setLetterSpacing(0.09f);
        return add(parent,label,gap);
    }

    private void paint(Button button, int fill, int ink, int border) {
        button.setTextColor(ink);
        button.setBackgroundTintList(null);
        button.setBackground(new RippleDrawable(ColorStateList.valueOf(0x338998af),box(fill,13,border),null));
    }

    private Button button(LinearLayout parent, String title, int gap, Runnable click) {
        var b = new Button(this);
        b.setAllCaps(false);
        b.setText(title);
        b.setTextSize(16);
        b.setLetterSpacing(0);
        b.setStateListAnimator(null);
        b.setMinHeight(dp(50));
        b.setPadding(dp(12),dp(10),dp(12),dp(10));
        b.setOnClickListener(v -> click.run());
        paint(b,PANEL,WHITE,LINE);
        return add(parent,b,gap);
    }

    private EditText field(LinearLayout parent, String title, int length) {
        TextView label = text(parent,title,14,MUTED,16);
        var v = new EditText(this);
        v.setId(View.generateViewId());
        label.setLabelFor(v.getId());
        v.setSaveEnabled(false);
        v.setTextColor(WHITE);
        v.setHintTextColor(0xff8697af);
        v.setTextSize(18);
        v.setSingleLine();
        v.setMinHeight(dp(54));
        v.setFilters(new InputFilter[]{new InputFilter.LengthFilter(length)});
        v.setBackgroundTintList(null);
        v.setBackground(box(BG,12,LINE));
        v.setPadding(dp(14),dp(12),dp(14),dp(12));
        v.setOnFocusChangeListener((view,focused) -> view.setBackground(box(BG,12,focused ? ACCENT[mode] : LINE)));
        return add(parent,v,7);
    }

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        scroll = new ScrollView(this);
        scroll.setFillViewport(true);
        scroll.setFitsSystemWindows(true);
        scroll.setBackgroundColor(BG);
        var form = new LinearLayout(this);
        form.setOrientation(LinearLayout.VERTICAL);
        int side = Math.max(dp(20),(getResources().getDisplayMetrics().widthPixels-dp(540))/2);
        form.setPadding(side,dp(24),side,dp(28));
        scroll.addView(form);
        setContentView(scroll);

        var header = add(form,new LinearLayout(this),0);
        header.setGravity(Gravity.CENTER_VERTICAL);
        var mark = new ImageView(this);
        mark.setImageResource(R.drawable.shatter);
        header.addView(mark,dp(44),dp(44));
        var title = text(header,"Shatter Link",23,WHITE,0);
        title.setPadding(dp(12),0,dp(4),0);
        title.setLayoutParams(new LinearLayout.LayoutParams(0,WRAP_CONTENT,1));
        badge = text(header,"IDLE",11,MUTED,0);
        badge.setLayoutParams(new LinearLayout.LayoutParams(WRAP_CONTENT,WRAP_CONTENT));
        badge.setPadding(dp(10),dp(6),dp(10),dp(6));
        badge.setBackground(box(PANEL,16,0));

        setup = column(form,26,false);
        var tabs = add(setup,new LinearLayout(this),0);
        tabs.setBackground(box(PANEL,16,0));
        tabs.setPadding(dp(4),dp(4),dp(4),dp(4));
        String[] titles = {"Send","Listen","Both"};
        for (int i=0;i<3;i++) {
            final int index = i;
            Button tab = button(tabs,titles[i],0,() -> choose(index));
            tab.setLayoutParams(new LinearLayout.LayoutParams(0,WRAP_CONTENT,1));
            tab.setPadding(dp(4),dp(10),dp(4),dp(10));
            modes[i] = tab;
        }
        description = text(setup,"",15,MUTED,16);
        sendPanel = column(setup,18,true);
        text(sendPanel,"SEND   /   OUTGOING",12,SEND,0);
        text(sendPanel,"Phone playback",21,WHITE,5);
        channel = field(sendPanel,"Channel name",15);
        channel.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        channel.setText(state == null ? getPreferences(0).getString("Send to Mixer","Phone") : state.getString("channel"));
        encrypt = add(sendPanel,new Switch(this),10);
        encrypt.setMinHeight(dp(48));
        encrypt.setText("Encrypt outgoing audio");
        encrypt.setTextColor(WHITE);
        encrypt.setTextSize(15);
        encrypt.setSwitchPadding(dp(12));
        encrypt.setChecked(state != null && state.getBoolean("encrypt"));
        text(sendPanel,"Only supported app audio is shared. Your microphone and video stay private.",14,MUTED,3);

        playPanel = column(setup,18,true);
        text(playPanel,"PLAY   /   INCOMING",12,PLAY,0);
        text(playPanel,"Nearby broadcasts",21,WHITE,5);
        scanHint = text(playPanel,"Start a send on the other device, then scan.",14,MUTED,8);
        scan = button(playPanel,"Scan local network",12,this::browse);
        paint(scan,0xff19373e,PLAY,0);
        results = column(playPanel,0,false);
        code = field(playPanel,"Sender’s 8-digit code",8);
        code.setInputType(InputType.TYPE_CLASS_NUMBER | InputType.TYPE_NUMBER_VARIATION_PASSWORD);
        code.setHint("00000000");
        code.setLetterSpacing(0.16f);
        code.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        error = text(setup,"",15,ERROR,12);
        error.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        error.setVisibility(View.GONE);
        start = button(setup,"",18,this::startLink);
        start.setMinHeight(dp(56));

        session = column(form,26,true);
        status = text(session,"",23,WHITE,0);
        status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE);
        pairing = text(session,"",32,SEND,18);
        pairing.setTypeface(Typeface.MONOSPACE,Typeface.BOLD);
        pairing.setGravity(Gravity.CENTER);
        pairing.setBackground(box(BG,14,0));
        pairing.setPadding(0,dp(18),0,dp(18));
        pairing.setAutoSizeTextTypeUniformWithConfiguration(16,32,1,android.util.TypedValue.COMPLEX_UNIT_SP);
        pairing.setMaxLines(1);
        outgoing = text(session,"",16,SEND,16);
        incoming = text(session,"",16,PLAY,16);
        Button stop = button(session,"Stop session",22,() -> stopService(new Intent(this,LinkService.class)));
        paint(stop,0xff422733,ERROR,0);
        text(form,"Use a trusted local network. Both devices must be on the same LAN.",13,MUTED,18);
        if (state != null) pending = state.getParcelable("pending");
        choose(state == null ? 0 : state.getInt("mode"));
    }

    private void choose(int index) {
        mode = index;
        error.setVisibility(View.GONE);
        for (int i=0;i<3;i++) {
            modes[i].setSelected(i==index);
            paint(modes[i],i==index ? ACCENT[index] : PANEL,i==index ? BG : MUTED,0);
        }
        sendPanel.setVisibility(index==1 ? View.GONE : View.VISIBLE);
        playPanel.setVisibility(index==0 ? View.GONE : View.VISIBLE);
        description.setText(index==0 ? "Send audio to Shatter. A pairing code appears after you approve capture." :
            index==1 ? "Play a mix from Shatter through this phone." :
            "Listen to one mix and share phone playback on a separate channel. Each direction pairs separately.");
        start.setText(ACTION[index]);
        paint(start,ACCENT[index],BG,0);
    }

    private void problem(String message) {
        error.setText(message);
        error.setVisibility(View.VISIBLE);
        error.post(() -> scroll.smoothScrollTo(0, start.getBottom()));
    }

    private void browse() {
        if (scanning) return;
        scanning = true;
        scan.setEnabled(false);
        scan.setText("Scanning…");
        error.setVisibility(View.GONE);
        selected = null;
        code.setText("");
        results.removeAllViews();
        scanHint.setText("Looking for open channels…");
        new Thread(() -> {
            try {
                String list = LinkService.browse();
                String[] items = list.isEmpty() ? new String[0] : list.split("\n");
                runOnUiThread(() -> showOffers(items));
            } catch (java.io.IOException e) {
                runOnUiThread(() -> {
                    showOffers(new String[0]);
                    scanHint.setText("Scan failed. " + e.getMessage());
                });
            }
        },"ShatterScan").start();
    }

    private void showOffers(String[] items) {
        if (isDestroyed()) return;
        scanning = false;
        scan.setEnabled(true);
        scan.setText("Scan again");
        scanHint.setText(items.length == 0 ? "Nothing found. Check the sender and Wi-Fi connection." :
            "Select a channel and match its ID with the sender.");
        for (String item : items) {
            String title = item.substring(0,item.indexOf('@')) + "   ·   " + item.substring(item.length()-6)
                + "\n" + (item.contains("@E") ? "Encrypted" : "Unencrypted");
            Button row = button(results,title,10,() -> {});
            row.setGravity(Gravity.START | Gravity.CENTER_VERTICAL);
            row.setOnClickListener(v -> {
                if (!item.equals(selected)) code.setText("");
                selected = item;
                for (int i=0;i<results.getChildCount();i++) {
                    Button b = (Button)results.getChildAt(i);
                    b.setSelected(b==v);
                    paint(b,b==v ? 0xff19373e : PANEL,b==v ? PLAY : WHITE,b==v ? PLAY : LINE);
                }
                code.requestFocus();
                getSystemService(InputMethodManager.class).showSoftInput(code,InputMethodManager.SHOW_IMPLICIT);
            });
        }
    }

    private void startLink() {
        if (LinkService.active || pending != null || launching) return;
        boolean share = mode != 1, listen = mode != 0;
        String name = channel.getText().toString().trim(), pin = code.getText().toString();
        if (share && !name.matches("[A-Za-z0-9_][A-Za-z0-9_-]{0,14}")) {
            channel.setError("Use letters, numbers, underscores or hyphens. Start with a letter, number or underscore.");
            channel.requestFocus();
            return;
        }
        if (listen && selected == null) { problem("Select a nearby broadcast first."); return; }
        if (listen && !pin.matches("[0-9]{8}")) {
            code.setError("Enter all eight digits.");
            code.requestFocus();
            return;
        }
        if (share) getPreferences(0).edit().putString("Send to Mixer",name).apply();
        error.setVisibility(View.GONE);
        pending = new Intent(this,LinkService.class)
            .putExtra("encrypt",encrypt.isChecked())
            .putExtra("code",listen ? pin : "")
            .putExtra("send",share ? name : null)
            .putExtra("receive",listen ? selected : null);
        code.setText("");
        if (!share) { launch(); return; }
        if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO},1);
        else consent();
    }

    private void render() {
        boolean active = LinkService.active;
        if (active) launching = false;
        String send = LinkService.sharing, play = LinkService.listening;
        String key = active + "|" + send + "|" + play + "|" + LinkService.status;
        if (key.equals(lastStatus)) return;
        lastStatus = key;
        setup.setVisibility(active ? View.GONE : View.VISIBLE);
        session.setVisibility(active ? View.VISIBLE : View.GONE);
        if (!active) {
            badge.setText("IDLE");
            badge.setTextColor(MUTED);
            if (LinkService.status.startsWith("Error")) {
                launching = false;
                problem(LinkService.status);
            }
            return;
        }
        boolean live = (!send.isEmpty() || !play.isEmpty()) &&
            (send.isEmpty() || send.startsWith("Paired")) && (play.isEmpty() || play.startsWith("Paired"));
        badge.setText(live ? "LIVE" : "PAIRING");
        badge.setTextColor(live ? PLAY : SEND);
        boolean showCode = send.startsWith("Code ") && send.length() >= 13;
        status.setText(showCode ? "Enter this code on the receiver" : live ? "Audio connected" : "Connecting…");
        pairing.setVisibility(showCode ? View.VISIBLE : View.GONE);
        pairing.setText(showCode ? send.substring(5,9) + " " + send.substring(9,13) : "");
        outgoing.setVisibility(send.isEmpty() ? View.GONE : View.VISIBLE);
        incoming.setVisibility(play.isEmpty() ? View.GONE : View.VISIBLE);
        outgoing.setText("SEND   /   " + LinkService.sendName + "\n" +
            (showCode ? send.substring(13).trim() : send.replace("Paired mobile", "Connected")));
        incoming.setText("PLAY   /   " + LinkService.playName + "\n" + play.replace("Paired mobile","Connected"));
        scroll.scrollTo(0,0);
    }

    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            render();
            badge.postDelayed(this,300);
        }
    };
    @Override protected void onResume() { super.onResume(); refresh.run(); }
    @Override protected void onPause() { badge.removeCallbacks(refresh); super.onPause(); }
    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putParcelable("pending",pending);
        state.putString("channel",channel.getText().toString());
        state.putInt("mode",mode);
        state.putBoolean("encrypt",encrypt.isChecked());
    }

    private void consent() {
        startActivityForResult(getSystemService(MediaProjectionManager.class).createScreenCaptureIntent(),2);
    }
    private void launch() {
        launching = true;
        try { startForegroundService(pending); }
        catch (RuntimeException e) { launching = false; problem("Unable to start audio. " + e.getMessage()); }
        pending = null;
        start.postDelayed(() -> launching = false,2000);
    }
    @Override public void onRequestPermissionsResult(int request, String[] permissions, int[] results) {
        if (pending != null && request == 1 && results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED) consent();
        else { pending = null; problem("Allow audio capture to share playback."); }
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        if (pending != null && request == 2 && result == RESULT_OK && data != null) {
            pending.putExtra("token",data);
            launch();
        } else { pending = null; problem("Sharing cancelled. No audio was sent."); }
    }
}
