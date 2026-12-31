"use strict";
const el = id => document.getElementById(id);
const login = el("login"), rows = el("rows"), tools = el("tools");
let live = false, view = 0, version = 0, last = "", peer = "", timer;
function notice(text) {
    el("notice").textContent = text;
    clearTimeout(timer);
    timer = setTimeout(() => el("notice").textContent = "", 6000);
}
function session(on) {
    live = on;
    login.hidden = on;
    el("console").hidden = el("logout").hidden = !on;
    if (on) select(0);
    else {
        version++;
        rows.replaceChildren();
        tools.replaceChildren();
        el("state").textContent = "MANAGEMENT";
        peer = "";
    }
}
async function api(path, data) {
    const response = await fetch(path.startsWith("/") ? path : "/v1/" + path, {
        method: data ? "POST" : "GET",
        headers: {"X-Shatter":"portal", "Content-Type":"application/json"},
        body: data && JSON.stringify(data)
    });
    if (response.status === 401 && live) session(false);
    const result = await response.json();
    if (!response.ok) throw Error(result.error);
    return result;
}
login.onsubmit = async event => {
    event.preventDefault();
    try {
        await api("/login", Object.fromEntries(new FormData(login)));
        login.reset();
        session(true);
    } catch (e) { notice(e.message); }
};
el("logout").onclick = async () => {
    try { await api("/logout", {}); session(false); } catch(e) { notice(e.message); }
};
function add(parent, tag, text = "", cls = "") {
    const item = document.createElement(tag);
    item.className = cls;
    item.textContent = text;
    parent.append(item);
    return item;
}
const row = parent => add(parent,"div","","row");
function button(parent,label,action,cls) {
    const btn = add(parent,"button",label,cls);
    btn.onclick = async () => {
        btn.disabled = true;
        try { await action(); } catch (e) { notice(e.message); }
        finally { btn.disabled = false; }
    };
}
async function change(op, data) {
    const result = await api(op,data);
    notice(result.message);
    await refresh();
}
function select(index) {
    view = index;
    peer = last = "";
    tools.replaceChildren();
    rows.replaceChildren();
    document.querySelectorAll("nav button").forEach((btn,i) => btn.classList.toggle("active",i === view));
    if (view < 2) {
        for (const [type,label] of [["playback","New mix"],["capture","New virtual mic"]])
            button(tools,label,() => {
                const name = prompt(label + " name");
                if (name) return change("create",{name,type});
            });
        if (!view) add(tools,"small","Peak target −18 dBFS");
    } else if (view === 2) {
        for (const [op,label] of [["broadcast","Send audio"],["peer","Pair consoles"]])
            button(tools,label,() => {
                const name = prompt("Encrypted link name (1–15 characters)");
                if (name) return change(op,{name});
            });
        button(tools,"Browse LAN", async () => {
            const list = add(tools,"div");
            for (let attempt=0; attempt<4; ++attempt) {
                const offers = (await api("browse")).lines.filter(s => s.includes("@"));
                if (offers.length) {
                    for (const offer of offers) button(list,offer,() => {
                        const code = prompt("Eight-digit pairing code");
                        if (code) { list.remove(); return change("receive",{offer,code}); }
                    });
                    return;
                }
                await new Promise(resolve => setTimeout(resolve,500));
            }
            notice("No open broadcasts found");
        });
    } else {
        button(tools,"Start profiling",() => change("profile-start",{}));
        button(tools,"Stop profiling",async () => {
            const result = await api("profile-stop",{});
            add(tools,"pre",result.message);
        });
        for (const op of ["save","load"]) button(tools,op === "save" ? "Save show" : "Load show",() => {
            const name = prompt("Show name");
            if (name && confirm(op + " show “" + name + "”?")) return change(op,{name});
        });
    }
    refresh();
}
document.querySelectorAll("nav button").forEach((btn,i) => btn.onclick = () => select(i));
function mixer(data) {
    el("state").textContent = data.backend + " / " + data.show + (data.ready ? "" : " / offline");
    const signature = JSON.stringify(data.channels.map(c => [c.scope,c.id,c.name,c.link]));
    if (signature !== last) {
        last = signature;
        rows.replaceChildren();
        for (const c of data.channels) {
            const id = {scope:c.scope,id:c.id};
            const card = add(rows,"article");
            add(card,"small",c.scope + (c.link ? " / " + c.link : ""));
            const r = row(card);
            add(r,"b",c.name);
            const meter = add(r,"meter");
            meter.min = -60; meter.max = 0; meter.high = -1; meter.low = -18; meter.optimum = -18;
            meter.setAttribute("aria-label","Peak level in dBFS");
            button(r,"−",() => change("adjust",{...id,db:-1}));
            add(r,"output");
            button(r,"+",() => change("adjust",{...id,db:1}));
            button(r,"Mute",() => change("mute",{...id,muted:!card.muted}));
            button(r,"Set dB",() => {
                const db = prompt("Gain in dB");
                if (db && Number.isFinite(Number(db))) return change("gain",{...id,db:Number(db)});
            });
        }
    }
    data.channels.forEach((c,i) => {
        const card = rows.children[i];
        card.muted = c.muted;
        card.querySelector("meter").value = 20*Math.log10(Math.max(.001,c.peak));
        card.querySelector("output").textContent = (c.db === null ? "−∞" : c.db.toFixed(1)) + " dB";
        const mute = card.querySelectorAll("button")[2];
        mute.textContent = c.muted ? "Unmute" : "Mute";
        mute.classList.toggle("warn",c.muted);
    });
}
function routing({nodes}) {
    for (const n of nodes.filter(n => n.scope !== "device")) {
        const card = add(rows,"article"), title = row(card);
        const id = {scope:n.scope,id:n.id};
        add(title,"small",n.kind);
        add(title,"b",n.name);
        if (["app","stream"].includes(n.scope)) button(title,"Rename",() => {
            const name = prompt("New channel name",n.name);
            if (name) return change("rename",{...id,name});
        });
        if (["playback","virtual mic"].includes(n.kind)) button(title,"Delete",() => {
            if (confirm("Delete " + n.name + "?")) return change("delete",{id:n.id});
        });
        const output = n.scope === "output";
        for (const dest of nodes.filter(d => d.scope === (output ? "device" : "output"))) {
            const i = n.targets.indexOf(dest.id), r = row(card);
            const edge = {...id,target:dest.id};
            add(r,"b",dest.name);
            if (i >= 0 && !output) {
                for (const db of [-1,1]) button(r,db<0?"−1":"+1",() => change("send",{...edge,db}));
                button(r,n.sends[i].toFixed(1)+" dB · reset",() => change("reset-send",edge));
            }
            if (dest.kind === "offline" && i < 0) { r.remove(); continue; }
            if (!output || n.kind === "playback")
                button(r,i<0?"Connect":"Connected",() => change("route",{...edge,enabled:i<0}),i<0?"":"active");
            else if (i < 0) r.remove();
        }
    }
}
function links({lines,sharing,saved}) {
    for (const text of lines) {
        const r = row(add(rows,"article")), [kind,name] = text.split(" ");
        add(r,"b",text);
        if (!["Peer","Receive","Send"].includes(kind)) continue;
        if (kind === "Peer") button(r,"Sharing",() => {peer = name; return refresh();});
        button(r,"Stop",() => { if(confirm("Stop "+name+"?")) { peer=""; return change("stop",{name}); } });
    }
    if (saved.length) add(rows,"small","Saved devices. No code needed.");
    for (const s of saved) {
        const r = row(add(rows,"article"));
        add(r,"b",s.device + " / " + s.name);
        add(r,"small",s.kind + (s.encrypted ? " / encrypted" : "") + (s.online ? " / online" : " / offline"));
        button(r,"Connect",() => change("open",{id:s.id}));
        button(r,"Forget",() => {
            if (confirm("Forget " + s.device + " / " + s.name + "? You need a new code to connect again."))
                return change("forget",{id:s.id});
        });
    }
    if (!sharing) return;
    add(rows,"small",sharing.status);
    for (const c of sharing.channels) {
        const r = row(add(rows,"article"));
        add(r,"b",c.side + " / " + c.name + " · " + (c.muted?"muted":c.db+" dB"));
        const local = c.side === "local";
        const options = local ? ["off","route","edit"] : c.access === "edit" ? ["down","up",c.muted?"unmute":"mute"] : [];
        if (!local) add(r,"small",c.access);
        for (const access of options) button(r,access,() => change(local?"share":"edit",
            {name:peer,source:c.source,access}),c.access===access?"active":"");
    }
}
async function refresh() {
    if (!live) return;
    const ticket = ++version;
    try {
        const data = await api(["mixer","routing","links","health"][view]);
        if (ticket !== version) return;
        if (view === 2) data.saved = (await api("devices")).saved;
        if (ticket !== version) return;
        if (view === 2 && peer) {
            if (data.lines.some(line => line.startsWith("Peer "+peer+" "))) data.sharing = await api("channels",{name:peer});
            else peer = "";
        }
        if (ticket !== version) return;
        if (!view) return mixer(data);
        const signature = JSON.stringify(data);
        if (last === signature) return;
        last = signature;
        rows.replaceChildren();
        if (view === 1) routing(data);
        else if (view === 2) links(data);
        else add(rows,"pre",data.message);
    } catch (e) { notice(e.message); }
}
async function poll() {
    if (live && !document.hidden) await refresh();
    setTimeout(poll,view ? 1800 : 350);
}
poll();
api("status").then(() => session(true)).catch(() => {});
