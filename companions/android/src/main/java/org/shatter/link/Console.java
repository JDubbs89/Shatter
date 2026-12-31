package org.shatter.link;

import android.util.Base64;
import java.io.*;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.cert.CertificateException;
import java.security.cert.X509Certificate;
import javax.net.ssl.*;
import org.json.JSONObject;

/** One console, in memory only. The first part of the API key pins its TLS certificate. */
final class Console {
    private final String base, token;
    private final SSLSocketFactory sockets;
    private final String pin;

    Console(String host, String key) throws Exception {
        if (!host.matches("[a-zA-Z0-9.-]+") || !key.matches("[a-zA-Z0-9_-]{43}\\.[a-zA-Z0-9_-]{32}"))
            throw new IOException("Enter the console hostname or IPv4 address and full API key.");
        base = "https://" + host + ":8743/v1/";
        token = key;
        pin = key.substring(0,43);
        SSLContext context = SSLContext.getInstance("TLS");
        context.init(null,new TrustManager[]{new X509TrustManager() {
            public X509Certificate[] getAcceptedIssuers() { return new X509Certificate[0]; }
            public void checkClientTrusted(X509Certificate[] certs,String auth) throws CertificateException {
                throw new CertificateException();
            }
            public void checkServerTrusted(X509Certificate[] chain,String auth) throws CertificateException {
                if (chain.length == 0 || !matches(chain[0])) throw new CertificateException("Console identity mismatch");
                chain[0].checkValidity();
            }
        }},null);
        sockets = context.getSocketFactory();
    }

    private boolean matches(java.security.cert.Certificate cert) {
        try {
            byte[] digest = MessageDigest.getInstance("SHA-256").digest(cert.getEncoded());
            return pin.equals(Base64.encodeToString(digest, Base64.URL_SAFE|Base64.NO_WRAP|Base64.NO_PADDING));
        } catch (Exception e) { return false; }
    }

    JSONObject call(String action, Object... args) throws Exception {
        HttpsURLConnection conn = (HttpsURLConnection)new URL(base + action).openConnection();
        try {
            conn.setSSLSocketFactory(sockets);
            conn.setHostnameVerifier((name,session) -> {
                try { return matches(session.getPeerCertificates()[0]); }
                catch (SSLPeerUnverifiedException e) { return false; }
            });
            conn.setInstanceFollowRedirects(false);
            conn.setConnectTimeout(4000);
            conn.setReadTimeout(6000);
            conn.setRequestProperty("Authorization","Bearer " + token);
            if (args.length != 0) {
                JSONObject body = new JSONObject();
                for (int i=0; i<args.length; i+=2) body.put((String)args[i],args[i+1]);
                conn.setDoOutput(true);
                conn.setRequestProperty("Content-Type","application/json");
                try (OutputStream out = conn.getOutputStream()) {
                    out.write(body.toString().getBytes(StandardCharsets.UTF_8));
                }
            }
            int status = conn.getResponseCode();
            InputStream stream = status == 200 ? conn.getInputStream() : conn.getErrorStream();
            if (stream == null) throw new IOException("Console returned HTTP " + status);
            try (BufferedReader reader = new BufferedReader(new InputStreamReader(stream, StandardCharsets.UTF_8))) {
                JSONObject result = new JSONObject(reader.readLine());
                if (status != 200) throw new IOException(result.optString("error","Console request failed"));
                return result;
            }
        } finally { conn.disconnect(); }
    }

    // The console keeps an output channel and a saved device for each link name.
    // Reusing this phone's name keeps their settings and does not use up slots.
    void release(String name) {
        try { call("stop","name",name); } catch (Exception ignored) {}
    }

    private static boolean targets(JSONObject node, String id) throws org.json.JSONException {
        var targets = node.getJSONArray("targets");
        for (int i=0; i<targets.length(); i++) if (id.equals(targets.getString(i))) return true;
        return false;
    }

    private static String device(org.json.JSONArray nodes, String name) throws org.json.JSONException {
        for (int i=0; i<nodes.length(); i++) {
            JSONObject node = nodes.getJSONObject(i);
            if (node.getString("scope").equals("device") && node.getString("kind").equals("device link")
                && node.getString("name").equals(name)) return node.getString("id");
        }
        return null;
    }

    // Play only the selected mix. The console reattaches earlier ones by link
    // name. False until it has done so.
    private boolean select(String name, String mix) throws Exception {
        var nodes = call("routing").getJSONArray("nodes");
        String device = device(nodes,name);
        if (device == null) return false;
        for (int i=0; i<nodes.length(); i++) {
            JSONObject node = nodes.getJSONObject(i);
            if (node.getString("scope").equals("output") && node.getString("kind").equals("device link")
                && node.getString("name").equals(name) && !targets(node,device)) return false;
        }
        for (int i=0; i<nodes.length(); i++) {
            JSONObject node = nodes.getJSONObject(i);
            if (!node.getString("scope").equals("output") || !node.getString("kind").equals("playback")) continue;
            boolean wanted = node.getString("id").equals(mix);
            if (wanted != targets(node,device))
                call("route","scope","output","id",node.getString("id"),"target",device,"enabled",wanted);
        }
        return true;
    }

    // Reuse normal encrypted discovery and pairing. Only attach the selected
    // playback mix after its Shatter send appears in the PipeWire registry.
    String[] listen(String name, String mix) throws Exception {
        release(name);
        // The stopped send leaves the registry shortly after. Do not route to it.
        for (int i=0; i<10 && device(call("routing").getJSONArray("nodes"),name) != null; i++) Thread.sleep(200);
        JSONObject invite = call("broadcast","name",name,"encrypted",true);
        try {
            String code = invite.getString("code"), suffix = invite.getString("suffix");
            for (int attempt=0; attempt<6; ++attempt) {
                for (String offer : LinkService.browse().split("\n")) {
                    if (!offer.startsWith(name+"@E") || !offer.endsWith(suffix)) continue;
                    if (select(name,mix)) return new String[]{offer,code};
                }
                Thread.sleep(300);
            }
            throw new IOException("No matching encrypted broadcast. Check Wi-Fi and the console output.");
        } catch (Exception failure) {
            release(name);
            throw failure;
        }
    }
}
