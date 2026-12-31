package org.shatter.link;

import android.app.Activity;
import org.json.JSONObject;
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
    private static final int[] ACCENT = {SEND, PLAY, BOTH, PLAY};
    private static final int SAVED = 3, OFF = 0xff5b6a80;
    private static final String[] ACTION = {"Start sharing", "Start listening", "Share and listen", ""};
    private final Button[] modes = new Button[4];
    private ScrollView scroll;
    private LinearLayout setup, savedPanel, sendPanel, playPanel, results, session;
    private TextView description, scanHint, error, status, pairing, outgoing, incoming, badge, muteNote, quietHint;
    private LevelView sendLevel, playLevel;
    private Button start, scan;
    private EditText channel, code;
    private Switch encrypt, quiet;
    private Intent pending;
    private int mode;
    private String selected;
    private boolean launching, scanning;
    private long directory, ignoreCalls;
    private java.util.List<SavedLinks.Item> links = java.util.List.of();
    private java.util.Set<String> online = java.util.Set.of();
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

        button(form,"Manage console",16,() -> {
            management.setVisibility(management.getVisibility()==View.VISIBLE ? View.GONE : View.VISIBLE);
            if (console != null && management.getVisibility()==View.VISIBLE) refreshConsole();
        });
        management = column(form,12,true);
        management.setVisibility(View.GONE);
        credentials = column(management,0,false);
        text(credentials,"Enable LAN access in Shatter settings, then paste your API key.",14,MUTED,0);
        var host = field(credentials,"Console host or IPv4 address",253);
        host.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI);
        var key = field(credentials,"API key",128);
        key.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_PASSWORD);
        key.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
        button(credentials,"Connect",16,() -> {
            String address = host.getText().toString().trim(), token = key.getText().toString().trim();
            task(() -> {
                Console next = new Console(address,token);
                next.call("status");
                return () -> {
                    console = next;
                    key.setText("");
                    credentials.setVisibility(View.GONE);
                    refreshConsole();
                };
            });
        });
        message = text(management,"",14,PLAY,8);
        controls = column(management,0,false);
        console = (Console)getLastNonConfigurationInstance();
        if (console != null) credentials.setVisibility(View.GONE);
        setup = column(form,26,false);
        var tabs = add(setup,new LinearLayout(this),0);
        tabs.setBackground(box(PANEL,16,0));
        tabs.setPadding(dp(4),dp(4),dp(4),dp(4));
        String[] titles = {"Send","Listen","Both","Saved"};
        for (int index : new int[]{SAVED,0,1,2}) {
            Button tab = button(tabs,titles[index],0,() -> choose(index));
            tab.setLayoutParams(new LinearLayout.LayoutParams(0,WRAP_CONTENT,1));
            tab.setPadding(dp(2),dp(10),dp(2),dp(10));
            tab.setMinWidth(0);
            tab.setMinimumWidth(0);
            tab.setMaxLines(1);
            modes[index] = tab;
        }
        description = text(setup,"",15,MUTED,16);
        savedPanel = column(setup,6,false);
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
        quiet = add(sendPanel,new Switch(this),4);
        quiet.setMinHeight(dp(48));
        quiet.setText("Mute this phone while sending");
        quiet.setTextColor(WHITE);
        quiet.setTextSize(15);
        quiet.setSwitchPadding(dp(12));
        quiet.setChecked(getPreferences(0).getBoolean("quiet",true));
        quiet.setOnCheckedChangeListener((view,on) -> getPreferences(0).edit().putBoolean("quiet",on).apply());
        quietHint = text(sendPanel,"",14,MUTED,0);
        text(sendPanel,"Only supported app audio is shared. Your microphone and video stay private.",14,MUTED,10);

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
        sendLevel = add(session,new LevelView(this,"Outgoing",SEND),8);
        muteNote = text(session,"",14,MUTED,4);
        incoming = text(session,"",16,PLAY,16);
        playLevel = add(session,new LevelView(this,"Incoming",PLAY),8);
        Button stop = button(session,"Stop session",22,() -> {
            // A connected device is told to stop. One that is not would call straight back.
            if (!LinkService.sharing.startsWith("Paired") && !LinkService.listening.startsWith("Paired")) ignoreCalls();
            stopService(new Intent(this,LinkService.class));
        });
        paint(stop,0xff422733,ERROR,0);
        text(form,"Use a trusted local network. Both devices must be on the same LAN.",13,MUTED,18);
        if (state != null) pending = state.getParcelable("pending");
        links = SavedLinks.load(this);
        choose(state != null ? state.getInt("mode") : links.isEmpty() ? 0 : SAVED);
    }

    private LinearLayout management, credentials, controls;
    private TextView message;
    private Console console;
    private boolean busy, pairAfterConsent;
    @Override public Object onRetainNonConfigurationInstance() { return console; }
    private interface Task { Runnable work() throws Exception; }

    private void task(Task task) {
        if (busy) return;
        busy = true;
        message.setTextColor(MUTED);
        message.setText("Contacting console…");
        new Thread(() -> {
            try {
                Runnable done = task.work();
                runOnUiThread(() -> {
                    busy = false;
                    if (isDestroyed()) return;
                    message.setTextColor(PLAY);
                    message.setText("Connected");
                    done.run();
                });
            } catch (Exception e) {
                runOnUiThread(() -> {
                    busy = false;
                    message.setTextColor(ERROR);
                    message.setText(e.getMessage() == null ? "Could not reach console" : e.getMessage());
                });
            }
        },"ShatterConsole").start();
    }

    /** A link name of at most 15 characters that this phone reuses for quick links. */
    private String quickName(String prefix) {
        String id = getPreferences(0).getString("quick","");
        if (id.isEmpty()) {
            // Names are public on the network, so this is not the pairing identifier.
            id = java.util.UUID.randomUUID().toString().substring(0,8);
            getPreferences(0).edit().putString("quick",id).apply();
        }
        return prefix + id;
    }

    private void pairBroadcast(String offer,String pin) {
        String name = quickName("Mobile_");
        task(() -> {
            // An earlier session of this phone may still be waiting for it.
            if (offer.startsWith(name + "@")) console.release(name);
            console.call("receive","offer",offer,"code",pin);
            return this::refreshConsole;
        });
    }

    private void change(String action,Object... args) {
        task(() -> { console.call(action,args); return this::refreshConsole; });
    }

    private void refreshConsole() {
        task(() -> {
            var channels = console.call("mixer").getJSONArray("channels");
            var nodes = console.call("routing").getJSONArray("nodes");
            var links = console.call("links").getJSONArray("lines");
            var saved = console.call("devices").getJSONArray("saved");
            return () -> {
                controls.removeAllViews();
                button(controls,"Refresh",8,this::refreshConsole);
                button(controls,"Disconnect console",8,() -> {
                    if (busy) return;
                    pairAfterConsent = false;
                    console = null;
                    controls.removeAllViews();
                    message.setText("");
                    credentials.setVisibility(View.VISIBLE);
                });
                text(controls,"Quick links",19,WHITE,20);
                String currentInvite = LinkService.sharing;
                if (currentInvite.startsWith("Code ") && currentInvite.length() >= 13) {
                    String offer = LinkService.invitation;
                    String pin = currentInvite.substring(5,13);
                    button(controls,"Pair this phone’s broadcast",10,() -> {
                        if (offer.equals(LinkService.invitation) && !offer.isEmpty())
                            pairBroadcast(offer,pin);
                    });
                } else if (!LinkService.active) {
                    text(controls,"Share phone playback or listen to a named mix. Quick links use encryption.",14,MUTED,8);
                    button(controls,"Send phone audio",10,() -> {
                        if (busy || LinkService.active || launching || pending != null) return;
                        choose(0);
                        channel.setText(quickName("Mobile_"));
                        encrypt.setChecked(true);
                        pairAfterConsent = true;
                        startLink();
                    });
                    for (int i=0;i<nodes.length();i++) {
                        JSONObject n = nodes.optJSONObject(i);
                        if (!"playback".equals(n.optString("kind"))) continue;
                        button(controls,"Listen to " + n.optString("name"),10,() -> {
                            if (LinkService.active || launching || pending != null) return;
                            String name = quickName("Phone_");
                            task(() -> {
                                String[] link = console.listen(name,n.optString("id"));
                                return () -> {
                                    choose(1);
                                    selected = link[0];
                                    code.setText(link[1]);
                                    startLink();
                                };
                            });
                        });
                    }
                }
                for (int i=0;i<links.length();i++) {
                    String link = links.optString(i);
                    String[] parts = link.split(" ");
                    if (!parts[0].matches("Peer|Send|Receive")) continue;
                    text(controls,link,14,MUTED,12);
                    button(controls,"Stop " + parts[1],6,() -> change("stop","name",parts[1]));
                }
                if (saved.length() > 0) text(controls,"Saved on console",19,WHITE,20);
                for (int i=0;i<saved.length();i++) {
                    JSONObject s = saved.optJSONObject(i);
                    String id = s.optString("id"), label = s.optString("device") + " / " + s.optString("name");
                    text(controls,label + "   ·   " + s.optString("kind") + "   /   " +
                        (s.optBoolean("online") ? "online" : "offline"),14,MUTED,12);
                    button(controls,"Connect " + s.optString("name"),6,() -> change("open","id",id));
                    button(controls,"Forget " + s.optString("name"),6,() ->
                        new android.app.AlertDialog.Builder(this).setTitle("Forget " + label + "?")
                            .setMessage("The console needs a new pairing code to connect again.")
                            .setNegativeButton("Cancel",null)
                            .setPositiveButton("Forget",(d,w) -> change("forget","id",id)).show());
                }
                text(controls,"Mixer",19,WHITE,20);
                button(controls,"Create mix or virtual mic",10,() -> {
                    var name = new EditText(this);
                    name.setHint("Channel name");
                    new android.app.AlertDialog.Builder(this).setTitle("New channel").setView(name)
                        .setPositiveButton("Mix",(d,w) -> change("create","name",name.getText().toString(),"type","playback"))
                        .setNeutralButton("Virtual mic",(d,w) -> change("create","name",name.getText().toString(),"type","capture"))
                        .setNegativeButton("Cancel",null).show();
                });
                for (int i=0;i<channels.length();i++) {
                    JSONObject c = channels.optJSONObject(i);
                    String scope = c.optString("scope"), id = c.optString("id");
                    String db = c.isNull("db") ? "−∞" : String.format(java.util.Locale.ROOT,"%.1f",c.optDouble("db"));
                    text(controls,c.optString("name")+"   ·   "+scope+"   /   "+db+" dB",15,WHITE,16);
                    var bar = add(controls,new LinearLayout(this),8);
                    for (int delta : new int[]{-1,0,1}) {
                        boolean muted = c.optBoolean("muted");
                        Button b = button(bar,delta < 0 ? "−1" : delta > 0 ? "+1" : muted ? "Unmute" : "Mute",0,() -> {
                            if (delta == 0) change("mute","scope",scope,"id",id,"muted",!muted);
                            else change("adjust","scope",scope,"id",id,"db",delta);
                        });
                        b.setLayoutParams(new LinearLayout.LayoutParams(0,WRAP_CONTENT,delta==0?1.7f:1));
                    }
                    for (int j=0; j<nodes.length(); j++) {
                        JSONObject node = nodes.optJSONObject(j);
                        if (!scope.equals(node.optString("scope")) || !id.equals(node.optString("id"))) continue;
                        if ("output".equals(scope) && !"playback".equals(node.optString("kind"))) continue;
                        button(controls,"Routes",6,() -> showRoutes(node,nodes));
                        break;
                    }
                }
            };
        });
    }

    private void showRoutes(JSONObject node,org.json.JSONArray nodes) {
        String scope = node.optString("scope");
        String kind = "output".equals(scope) ? "device" : "output";
        var targets = node.optJSONArray("targets");
        var labels = new java.util.ArrayList<String>();
        var changes = new java.util.ArrayList<Runnable>();
        for (int i=0;i<nodes.length();i++) {
            JSONObject dest = nodes.optJSONObject(i);
            if (!kind.equals(dest.optString("scope")) || "offline".equals(dest.optString("kind"))) continue;
            String id = dest.optString("id");
            boolean connected = false;
            for (int j=0;j<targets.length();j++) if (id.equals(targets.optString(j))) connected = true;
            boolean enable = !connected;
            labels.add((enable ? "Connect to " : "Disconnect from ") + dest.optString("name"));
            changes.add(() -> change("route","scope",scope,"id",node.optString("id"),"target",id,"enabled",enable));
        }
        new android.app.AlertDialog.Builder(this).setTitle(node.optString("name"))
            .setItems(labels.toArray(new String[0]),(dialog,i) -> changes.get(i).run())
            .setNegativeButton("Close",null).show();
    }

    private void choose(int index) {
        mode = index;
        error.setVisibility(View.GONE);
        for (int i=0;i<4;i++) {
            modes[i].setSelected(i==index);
            paint(modes[i],i==index ? ACCENT[index] : PANEL,i==index ? BG : MUTED,0);
        }
        sendPanel.setVisibility(index==1 || index==SAVED ? View.GONE : View.VISIBLE);
        playPanel.setVisibility(index==0 || index==SAVED ? View.GONE : View.VISIBLE);
        savedPanel.setVisibility(index==SAVED ? View.VISIBLE : View.GONE);
        start.setVisibility(index==SAVED ? View.GONE : View.VISIBLE);
        if (index==SAVED) showSaved();
        else description.setText(index==0 ? "Send audio to Shatter. A pairing code appears after you approve capture." :
            index==1 ? "Play a mix from Shatter through this phone." :
            "Listen to one mix and share phone playback on a separate channel. Each direction pairs separately.");
        quiet.setEnabled(index!=2);
        quiet.setAlpha(index==2 ? 0.5f : 1);
        quietHint.setText(index==2 ? "Not available while listening. It would also mute the incoming mix." :
            "Shatter gets full volume whatever this phone's volume is.");
        start.setText(ACTION[index]);
        paint(start,ACCENT[index],BG,0);
    }

    private static String key(SavedLinks.Item item) { return item.deviceId; }

    /** One card per device, with a button for each saved direction. */
    private void showSaved() {
        description.setText(links.isEmpty() ? "Devices you pair with a code appear here." :
            "Connect without a code. Keep this app open to let a saved device connect to it.");
        savedPanel.removeAllViews();
        var devices = new java.util.LinkedHashMap<String,java.util.List<SavedLinks.Item>>();
        for (var item : links) devices.computeIfAbsent(key(item),k -> new java.util.ArrayList<>()).add(item);
        var cards = new java.util.ArrayList<>(devices.values());
        cards.sort(java.util.Comparator.comparing(card -> card.stream().noneMatch(i -> online.contains(i.id))));
        for (var card : cards) {
            boolean here = card.stream().anyMatch(i -> online.contains(i.id));
            var panel = column(savedPanel,12,true);
            text(panel,here ? "●  ONLINE" : "○  OFFLINE",12,here ? PLAY : MUTED,0);
            text(panel,card.get(0).device,21,here ? WHITE : MUTED,5);
            SavedLinks.Item send = null, play = null;
            for (var item : card) {
                boolean up = online.contains(item.id);
                if (item.sends) { if (send == null && up) send = item; }
                else if (play == null && up) play = item;
                Button b = button(panel,(item.sends ? "Send   /   " : "Listen   /   ") + item.name +
                    (item.encrypted ? "   ·   Encrypted" : ""),10,() -> openSaved(item.sends ? item : null,item.sends ? null : item));
                paint(b,PANEL,up ? item.sends ? SEND : PLAY : OFF,up ? item.sends ? SEND : PLAY : LINE);
                b.setEnabled(up);
                b.setOnLongClickListener(v -> { forget(item); return true; });
            }
            if (send != null && play != null) {
                final var s = send;
                final var p = play;
                paint(button(panel,"Share and listen",10,() -> openSaved(s,p)),BOTH,BG,0);
            }
            Button forget = button(panel,"Forget",10,() -> forget(card.toArray(new SavedLinks.Item[0])));
            paint(forget,PANEL,MUTED,0);
        }
    }

    private void forget(SavedLinks.Item... items) {
        new android.app.AlertDialog.Builder(this)
            .setTitle("Forget " + items[0].device + "?")
            .setMessage("You need a new pairing code to connect again.")
            .setNegativeButton("Cancel",null)
            .setPositiveButton("Forget",(dialog,which) -> {
                for (var item : items) SavedLinks.forget(this,item.id);
                closeDirectory();
                links = SavedLinks.load(this);
                choose(SAVED);
            }).show();
    }

    private void openSaved(SavedLinks.Item send, SavedLinks.Item play) {
        if (LinkService.active || pending != null || launching) return;
        error.setVisibility(View.GONE);
        pending = new Intent(this,LinkService.class)
            .putExtra("quiet",getPreferences(0).getBoolean("quiet",true))
            .putExtra("send",send == null ? null : send.name)
            .putExtra("savedSend",send == null ? null : send.line)
            .putExtra("receive",play == null ? null : play.name)
            .putExtra("savedReceive",play == null ? null : play.line);
        begin(send != null);
    }

    // The other end gives up calling after two minutes.
    private void ignoreCalls() { ignoreCalls = android.os.SystemClock.elapsedRealtime() + 125_000; }

    private void closeDirectory() {
        if (directory != 0) LinkService.closeDirectory(directory);
        directory = 0;
        online = java.util.Set.of();
    }

    /** While the app is open and idle, saved devices can find it and call it. */
    private void watchSaved() {
        if (LinkService.active || launching || pending != null) {
            if (LinkService.active) closeDirectory();
            return;
        }
        if (directory == 0) {
            links = SavedLinks.load(this);
            if (mode == SAVED) showSaved();
            if (links.isEmpty()) return;
            var lines = new StringBuilder();
            for (var item : links) lines.append(item.line).append('\n');
            directory = LinkService.openDirectory(lines.toString());
        }
        var seen = new java.util.HashSet<String>();
        SavedLinks.Item send = null, play = null;
        for (String row : LinkService.pollDirectory(directory).split("\n")) {
            if (row.startsWith("online ")) seen.add(row.substring(7));
            if (!row.startsWith("call ")) continue;
            for (var item : links) if (item.id.equals(row.substring(5))) {
                if (item.sends) send = item; else play = item;
            }
        }
        if (!seen.equals(online)) {
            online = seen;
            if (mode == SAVED) showSaved();
        }
        if ((send != null || play != null) && android.os.SystemClock.elapsedRealtime() >= ignoreCalls)
            openSaved(send,play);
    }

    private void problem(String message) {
        pairAfterConsent = false;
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
        if (LinkService.active || pending != null || launching || busy) return;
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
            .putExtra("quiet",quiet.isChecked())
            .putExtra("code",listen ? pin : "")
            .putExtra("send",share ? name : null)
            .putExtra("receive",listen ? selected : null);
        code.setText("");
        begin(share);
    }

    private void begin(boolean share) {
        if (!share) { launch(); return; }
        if (checkSelfPermission(android.Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED)
            requestPermissions(new String[]{android.Manifest.permission.RECORD_AUDIO},1);
        else consent();
    }

    private void render() {
        boolean active = LinkService.active;
        if (active) launching = false;
        String send = LinkService.sharing, play = LinkService.listening;
        String key = active + "|" + send + "|" + play + "|" + LinkService.status + "|" + LinkService.muteNote;
        if (key.equals(lastStatus)) return;
        boolean wasActive = lastStatus != null && lastStatus.startsWith("true");
        lastStatus = key;
        if (!active && !launching && pending == null) pairAfterConsent = false;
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
        boolean calling = send.startsWith("Calling") || play.startsWith("Calling");
        boolean lost = send.startsWith("Reconnecting") || play.startsWith("Reconnecting");
        badge.setText(live ? "LIVE" : lost ? "WAITING" : calling ? "CALLING" : "PAIRING");
        badge.setTextColor(live ? PLAY : SEND);
        boolean showCode = send.startsWith("Code ") && send.length() >= 13;
        status.setText(showCode ? "Enter this code on the receiver" : live ? "Audio connected" : lost ? "Connection lost. Reconnecting…" :
            calling ? "Calling the other device…" : "Connecting…");
        pairing.setVisibility(showCode ? View.VISIBLE : View.GONE);
        pairing.setText(showCode ? send.substring(5,9) + " " + send.substring(9,13) : "");
        outgoing.setVisibility(send.isEmpty() ? View.GONE : View.VISIBLE);
        incoming.setVisibility(play.isEmpty() ? View.GONE : View.VISIBLE);
        sendLevel.setVisibility(outgoing.getVisibility());
        playLevel.setVisibility(incoming.getVisibility());
        muteNote.setText(LinkService.muteNote);
        muteNote.setVisibility(LinkService.muteNote.isEmpty() ? View.GONE : View.VISIBLE);
        outgoing.setText("SEND   /   " + LinkService.sendName + "\n" +
            (showCode ? send.substring(13).trim() : send.replace("Paired mobile", "Connected")));
        incoming.setText("PLAY   /   " + LinkService.playName + "\n" + play.replace("Paired mobile","Connected"));
        if (wasActive) return;
        sendLevel.reset();
        playLevel.reset();
        scroll.scrollTo(0,0);
    }

    private final Runnable refresh = new Runnable() {
        @Override public void run() {
            render();
            watchSaved();
            String invite = LinkService.sharing;
            if (pairAfterConsent && console != null && !busy && LinkService.active &&
                    invite.startsWith("Code ") && invite.length() >= 13 && !LinkService.invitation.isEmpty()) {
                pairAfterConsent = false;
                pairBroadcast(LinkService.invitation,invite.substring(5,13));
            }
            badge.postDelayed(this,300);
        }
    };
    private final Runnable meters = new Runnable() {
        @Override public void run() {
            if (LinkService.active) {
                long now = android.os.SystemClock.elapsedRealtime();
                sendLevel.update(LinkService.takeSentPeak(),now);
                playLevel.update(LinkService.takePlayedPeak(),now);
            }
            badge.postDelayed(this,50);
        }
    };
    @Override protected void onResume() {
        super.onResume();
        if (!LinkService.active) LocalMute.recover(this);
        refresh.run();
        meters.run();
    }
    @Override protected void onPause() {
        badge.removeCallbacks(refresh);
        badge.removeCallbacks(meters);
        closeDirectory();
        super.onPause();
    }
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
        start.postDelayed(() -> {
            launching = false;
            if (!LinkService.active) pairAfterConsent = false;
        },2000);
    }
    @Override public void onRequestPermissionsResult(int request, String[] permissions, int[] results) {
        if (pending != null && request == 1 && results.length > 0 && results[0] == PackageManager.PERMISSION_GRANTED) consent();
        else { pending = null; ignoreCalls(); problem("Allow audio capture to share playback."); }
    }
    @Override protected void onActivityResult(int request, int result, Intent data) {
        if (pending != null && request == 2 && result == RESULT_OK && data != null) {
            pending.putExtra("token",data);
            launch();
        } else { pending = null; ignoreCalls(); problem("Sharing cancelled. No audio was sent."); }
    }
}
