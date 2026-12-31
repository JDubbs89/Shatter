package org.shatter.link;

import android.content.Context;
import android.content.SharedPreferences;
import android.os.Build;
import android.provider.Settings;
import java.util.ArrayList;
import java.util.List;

/**
 * Paired channels and the secrets that reopen them. They stay in this app's
 * private storage, which the manifest excludes from backups. The native link
 * code writes and checks the lines, so only a few fields are read here.
 */
final class SavedLinks {
    static final class Item {
        final String line, name, device, deviceId;
        final boolean sends, encrypted;
        String id = "";
        Item(String line) {
            this.line = line;
            String[] f = line.split(" ", 7);
            name = f[0];
            sends = f[2].equals("send");
            encrypted = f[3].equals("aes");
            deviceId = f[5];
            device = f[6].substring(1, f[6].length() - 1).replaceAll("\\\\(.)", "$1");
        }
        boolean replaces(Item old) {
            return deviceId.equals(old.deviceId) && name.equals(old.name) && sends == old.sends;
        }
    }

    private static SharedPreferences store(Context context) { return context.getSharedPreferences("saved", 0); }

    static synchronized List<Item> load(Context context) {
        var items = new ArrayList<Item>();
        for (String line : store(context).getString("links", "").split("\n")) {
            String id = LinkService.savedId(line);
            if (id.isEmpty()) continue;
            var item = new Item(line);
            item.id = id;
            items.add(item);
        }
        return items;
    }

    static synchronized void put(Context context, String line) {
        if (LinkService.savedId(line).isEmpty()) return;
        var fresh = new Item(line);
        var items = load(context);
        items.removeIf(fresh::replaces);
        items.add(0, fresh);
        write(context, items);
    }

    static synchronized void forget(Context context, String id) {
        var items = load(context);
        items.removeIf(item -> item.id.equals(id));
        write(context, items);
    }

    private static void write(Context context, List<Item> items) {
        var text = new StringBuilder();
        for (int i = 0; i < Math.min(32, items.size()); i++) text.append(items.get(i).line).append('\n');
        store(context).edit().putString("links", text.toString()).commit();
    }

    /** A random identifier for this installation, sent only to paired devices. */
    static synchronized String self(Context context) {
        String id = store(context).getString("self", "");
        if (!id.isEmpty()) return id;
        id = String.format("%016x", new java.security.SecureRandom().nextLong());
        store(context).edit().putString("self", id).commit();
        return id;
    }

    static String deviceName(Context context) {
        String name = Settings.Global.getString(context.getContentResolver(), "device_name");
        if (name == null || name.isBlank()) name = Build.MODEL;
        return name.replace('\u2019', '\'').replaceAll("[^ -~]", "");
    }
}
