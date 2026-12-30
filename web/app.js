"use strict";
/* mp3-player-wifi web UI: listener page (/) and admin page (/admin). No libraries. */
(function () {
  var $ = function (id) { return document.getElementById(id); };
  var NAME_MAX = 39;   /* file name bytes (UTF-8) */
  var GNAME_MAX = 15;  /* group name bytes */

  /* ---- shared helpers ---- */

  /* fetch wrapper: resolves {status, data}; status 0 = unreachable. form = urlencoded string or null. */
  function api(method, path, form, ctype) {
    var ctl = window.AbortController ? new AbortController() : null;
    var timer = setTimeout(function () { if (ctl) ctl.abort(); }, 5000);
    var opt = { method: method, cache: "no-store" };
    if (ctl) opt.signal = ctl.signal;
    if (form !== undefined && form !== null) {
      opt.body = form;
      opt.headers = { "Content-Type": ctype || "application/x-www-form-urlencoded" };
    }
    return fetch(path, opt).then(function (r) {
      var json = (r.headers.get("Content-Type") || "").indexOf("json") >= 0;
      return (json ? r.json() : r.text()).then(function (d) { return { status: r.status, data: d }; });
    }).catch(function () { return { status: 0, data: null }; })
      .then(function (res) { clearTimeout(timer); return res; });
  }

  function form(obj) { return new URLSearchParams(obj).toString(); }
  function pad(n) { return (n < 10 ? "0" : "") + n; }
  /* ms -> m:ss, or h:mm:ss when hours is set */
  function fmtTime(ms, hours) {
    var s = Math.max(0, Math.floor(ms / 1000));
    var h = Math.floor(s / 3600), m = Math.floor(s / 60) % 60;
    s %= 60;
    return hours ? h + ":" + pad(m) + ":" + pad(s) : (h * 60 + m) + ":" + pad(s);
  }
  function fmtSize(b) {
    if (b >= 1048576) return (b / 1048576).toFixed(1) + " MB";
    if (b >= 1024) return Math.round(b / 1024) + " KB";
    return b + " B";
  }
  function utf8len(s) { return new TextEncoder().encode(s).length; }
  /* Upload name: '/' and control chars -> '_'; too long -> keep extension, cut at a character boundary,
     trim trailing space/_/.; on collision with taken(name) append ~2, ~3 ... Fitting names stay unchanged. */
  function uploadName(name, taken) {
    var n = name.replace(/[\/\u0000-\u001f\u007f]/g, "_");
    if (utf8len(n) <= NAME_MAX) return n;
    var dot = n.lastIndexOf("."), ext = "", base = n;
    if (dot > 0 && utf8len(n.slice(dot)) <= 5) { ext = n.slice(dot); base = n.slice(0, dot); }
    function cut(b, max) {
      var chars = Array.from(b), out = "", len = 0;
      for (var i = 0; i < chars.length; i++) {
        var l = utf8len(chars[i]);
        if (len + l > max) break;
        out += chars[i]; len += l;
      }
      return out.replace(/[ _.]+$/, "");
    }
    var room = NAME_MAX - utf8len(ext), c = cut(base, room);
    var res = (c || "file") + ext;
    for (var k = 2; taken(res); k++) {
      var suf = "~" + k;
      res = (cut(base, room - suf.length) || "file") + suf + ext;
    }
    return res;
  }
  /* station file name without its playlist extension */
  function stationName(n) { return n.replace(/\.(m3u8?|pls)$/i, ""); }
  function el(tag, cls, text) {
    var e = document.createElement(tag);
    if (cls) e.className = cls;
    if (text !== undefined) e.textContent = text;
    return e;
  }
  var toastTimer = 0;
  function toast(msg) {
    var t = $("toast");
    t.textContent = msg;
    t.hidden = false;
    clearTimeout(toastTimer);
    toastTimer = setTimeout(function () { t.hidden = true; }, 2500);
  }
  function errText(st) {
    switch (st) {
      case 0: return "device unreachable";
      case 400: return "invalid request";
      case 404: return "not found";
      case 409: return "busy or already exists, try again";
      case 411: return "length required";
      case 413: return "file too large";
      case 415: return "not an MP3 file";
      case 507: return "storage full";
      default: return "error " + st;
    }
  }

  /* groups: id 0 = all files (player) / no group (file); 1-4 from /api/groups */
  var groups = { ok: false, rewind: 0, list: [] };
  function loadGroups() {
    return api("GET", "/api/groups").then(function (r) {
      groups.ok = !!(r.status === 200 && r.data && Array.isArray(r.data.groups));
      groups.list = groups.ok ? r.data.groups : [];
      groups.rewind = groups.ok ? r.data.rewind_s : 0;
      return groups.ok;
    });
  }
  function groupInfo(id) {
    for (var i = 0; i < groups.list.length; i++)
      if (groups.list[i].id === id) return groups.list[i];
    return null;
  }
  function groupName(id) {
    var g = groupInfo(id);
    return g && g.name ? g.name : "Group " + id;
  }
  function groupColor(id) {
    var g = groupInfo(id);
    return g ? g.color : "";
  }
  function fillGroupSelect(sel, firstLabel) {
    var v = sel.value;
    sel.textContent = "";
    sel.appendChild(new Option(firstLabel, "0"));
    for (var id = 1; id <= 4; id++) sel.appendChild(new Option(groupName(id), String(id)));
    if (v) sel.value = v;
  }

  /* Calls fn (returning a promise) every second while the page is visible. */
  function poll(fn, delay) {
    var timer = 0, busy = false;
    function run() {
      clearTimeout(timer);
      timer = 0;
      if (busy || document.visibilityState !== "visible") return;
      busy = true;
      fn().then(function () {
        busy = false;
        if (!timer && document.visibilityState === "visible") timer = setTimeout(run, delay ? delay() : 1000);
      });
    }
    document.addEventListener("visibilitychange", run);
    run();
    return run;   /* call to refresh now */
  }

  /* writes only on change (aria-live regions announce every write) */
  function setText(e, t) { if (e.textContent !== t) e.textContent = t; }

  function setOffline(off) { $("offline").hidden = !off; }

  /* file list sorted by list position */
  function loadFiles() {
    return api("GET", "/api/files").then(function (r) {
      if (r.status !== 200 || !Array.isArray(r.data)) return null;
      return r.data.sort(function (a, b) { return a.pos - b.pos; });
    });
  }

  /* ---- listener page ---- */

  function listener() {
    var st = null, files = [], filesCount = -1, filesAt = 0;
    var sel = $("group");

    function refresh() {
      return api("GET", "/api/status").then(function (r) {
        setOffline(r.status !== 200);
        if (r.status !== 200) return;
        st = r.data;
        var p = st.player;
        var stale = p.slot >= 0 && !files.some(function (f) { return f.slot === p.slot; });
        if (st.storage.files !== filesCount || (stale && Date.now() - filesAt > 5000)) {
          filesAt = Date.now();
          var cnt = st.storage.files;
          return loadFiles().then(function (l) { if (l) { files = l; filesCount = cnt; } render(); });
        }
        render();
      });
    }

    function render() {
      var p = st.player, g = p.group;
      if (document.activeElement !== sel) sel.value = String(g);
      var c = g > 0 ? groupColor(g) : "";
      if (c) document.documentElement.style.setProperty("--accent", c);
      else document.documentElement.style.removeProperty("--accent");

      setText($("name"), p.stream ? stationName(p.name) : (p.name || "No file"));
      var rad = !!p.stream;
      document.body.classList.toggle("stream", rad);
      $("radio").hidden = !rad;
      if (rad) renderRadio(p);
      var list = files.filter(function (f) { return g === 0 || f.group === g; });
      var idx = -1;
      for (var i = 0; i < list.length; i++) if (list[i].slot === p.slot) idx = i;
      $("count").textContent = (idx >= 0 ? idx + 1 : "\u2013") + " / " + list.length;
      var hours = p.dur_ms >= 3600000;
      $("time").textContent = fmtTime(p.time_ms, hours) + " / " + fmtTime(p.dur_ms, hours);
      var pct = p.dur_ms > 0 ? Math.min(100, 100 * p.time_ms / p.dur_ms) : 0;
      $("progress").firstChild.style.width = pct + "%";
      $("progress").setAttribute("aria-valuenow", Math.round(pct));

      var playing = p.state === "playing";
      var b = $("play");
      b.textContent = playing ? "\u275a\u275a Pause" : "\u25b6\ufe0e Play";
      b.setAttribute("aria-label", playing ? "Pause" : "Play");
      b.classList.toggle("on", playing);

      var db = p.volume_db;
      setText($("voltext"), db === 0 ? "0 dB (max)" : "\u2212" + db + " dB");
      $("volbar").firstChild.style.width = (100 * (60 - db) / 60) + "%";
      $("volbar").setAttribute("aria-valuenow", 60 - db);
      $("volup").disabled = db <= 0;
      $("voldn").disabled = db >= 60;

      $("wifi").textContent = "WiFi " + (st.wifi.state === "connected" ? st.wifi.rssi + " dBm" : st.wifi.state);
      var bs = st.board ? st.board.state : "?";
      $("board").textContent = "MP3 board: " + bs;
      $("noboard").hidden = bs !== "no device";
      $("free").textContent = st.storage.fs ? st.storage.free_mb + " MB free" + (st.storage.upload ? ", upload running" : "")
        : "storage not ready";
    }

    var RSTATE = { resolving: "Looking up server\u2026", connecting: "Connecting\u2026", head: "Connecting\u2026",
      playlist: "Connecting\u2026", buffering: "Buffering\u2026", retry: "Connection lost, reconnecting\u2026" };
    function renderRadio(p) {
      var r = p.radio || { state: "idle", title: "", error: "", underruns: 0, buffer_kb: 0 };
      var line = $("rline"), warn = false, t;
      if (r.state === "error") { t = r.error || "Stream error"; warn = true; }
      else if (r.state === "retry") { t = RSTATE.retry + (r.error ? " (" + r.error + ")" : ""); warn = true; }
      else if (r.state === "playing") t = r.title ? "Now playing: " + r.title : "Playing";
      else if (RSTATE[r.state]) t = RSTATE[r.state];
      else t = p.state === "paused" ? "Paused" : "Stopped";
      setText(line, t);
      line.classList.toggle("warn", warn);
      var kb = r.buffer_kb || 0;
      $("rbar").firstChild.style.width = Math.min(100, 100 * kb / 128) + "%";
      $("rbar").setAttribute("aria-valuenow", kb);
      setText($("rkb"), kb + " KB" + (r.underruns ? ", " + r.underruns + " underruns" : ""));
    }

    function send(f) {
      api("POST", "/api/player", f).then(function (r) {
        if (r.status === 409) toast("Busy, try again");
        else if (r.status !== 200) toast("Failed: " + errText(r.status));
        now();
      });
    }

    var now = poll(refresh);
    loadGroups().then(function () { fillGroupSelect(sel, "All"); if (st) render(); });
    sel.addEventListener("change", function () { send(form({ cmd: "group", g: sel.value })); sel.blur(); });
    $("play").addEventListener("click", function () {
      send("cmd=" + (st && st.player.state === "playing" ? "pause" : "play"));
    });
    document.querySelectorAll("[data-cmd]").forEach(function (b) {
      b.addEventListener("click", function () {
        send("cmd=" + b.dataset.cmd + (b.dataset.arg ? "&" + b.dataset.arg : ""));
      });
    });
    function vol(d) {
      if (!st) return;
      send("cmd=vol&db=" + Math.max(0, Math.min(60, st.player.volume_db + d)));
    }
    $("volup").addEventListener("click", function () { vol(-3); });
    $("voldn").addEventListener("click", function () { vol(3); });
  }

  /* @pure */
  /* rows matching text (case-insensitive substring) and group ("all" or numeric id string) */
  function filterFiles(files, text, grp) {
    var t = text.toLowerCase();
    return files.filter(function (f) {
      return (grp === "all" || f.group === Number(grp)) && (!t || f.name.toLowerCase().indexOf(t) >= 0);
    });
  }
  /* slots from last to cur inclusive in the visible order; just [cur] when last is not visible */
  function rangeSlots(visible, last, cur) {
    var a = -1, b = -1;
    visible.forEach(function (f, i) { if (f.slot === last) a = i; if (f.slot === cur) b = i; });
    if (b < 0) return [];
    if (a < 0) a = b;
    return visible.slice(Math.min(a, b), Math.max(a, b) + 1).map(function (f) { return f.slot; });
  }
  /* @endpure */

  /* ---- admin page ---- */

  function admin() {
    var files = [], filesCount = -1, freeMb = -1, selected = new Set(), curSlot = -1, working = false;
    var lastClick = -1, shown = [];
    var tbody = $("filerows"), msg = $("msg");

    function showMsg(text) { msg.textContent = text; msg.hidden = !text; }

    function reload() {
      return loadFiles().then(function (l) {
        if (!l) return false;
        files = l;
        var keep = new Set();
        files.forEach(function (f) { if (selected.has(f.slot)) keep.add(f.slot); });
        selected = keep;
        renderFiles();
        return true;
      });
    }

    function refresh() {
      return api("GET", "/api/status").then(function (r) {
        setOffline(r.status !== 200);
        if (r.status !== 200) return;
        var s = r.data, used = 0;
        freeMb = s.storage.fs ? s.storage.free_mb : -1;
        files.forEach(function (f) { used += f.size; });
        $("storage").textContent = s.storage.fs
          ? s.storage.files + " files, " + fmtSize(used) + " used, " + s.storage.free_mb + " free of " + s.storage.total_mb + " MB"
          : "storage not ready";
        var p = s.player;
        $("now").textContent = p.slot >= 0 ? p.state + ": " + p.name : p.state;
        if (p.slot !== curSlot) { curSlot = p.slot; markCurrent(); }
        if (s.storage.files !== filesCount && !working) {
          var cnt = s.storage.files;
          return reload().then(function (ok) { if (ok) filesCount = cnt; });
        }
      });
    }

    function markCurrent() {
      Array.prototype.forEach.call(tbody.rows, function (tr) {
        tr.classList.toggle("cur", Number(tr.dataset.slot) === curSlot);
      });
    }

    function groupCell(td, id) {
      if (id === 0) { td.textContent = "\u2013"; td.className = "dim"; return; }
      var d = el("span", "dot");
      if (groupColor(id)) d.style.background = groupColor(id);
      td.appendChild(d);
      td.appendChild(document.createTextNode(groupName(id)));
    }

    function renderFiles() {
      tbody.textContent = "";
      shown = filterFiles(files, $("ftext").value, $("fgroup").value);
      $("fcount").textContent = shown.length === files.length ? files.length + " files" :
        shown.length + " of " + files.length + " shown";
      if (!shown.length) {
        var tr = tbody.insertRow(), td = tr.insertCell();
        td.colSpan = 7;
        td.className = "dim";
        td.textContent = files.length ? "No matching files" : "No files";
      }
      shown.forEach(function (f) {
        var tr = tbody.insertRow();
        tr.dataset.slot = f.slot;
        var cb = el("input");
        cb.type = "checkbox";
        cb.checked = selected.has(f.slot);
        cb.setAttribute("aria-label", "Select " + f.name);
        tr.insertCell().appendChild(cb);
        tr.insertCell().textContent = f.pos + 1;
        tr.insertCell().textContent = f.name;
        groupCell(tr.insertCell(), f.group);
        tr.insertCell().textContent = f.stream ? "radio" : fmtTime(f.dur_ms, f.dur_ms >= 3600000);
        tr.insertCell().textContent = f.stream ? "\u2013" : f.kbps;
        tr.insertCell().textContent = fmtSize(f.size);
        for (var i = 4; i < 7; i++) tr.cells[i].className = "n";
        tr.cells[1].className = "n";
        tr.classList.toggle("sel", cb.checked);
      });
      markCurrent();
      updateSel();
    }

    tbody.addEventListener("click", function (e) {
      var tr = e.target.closest("tr");
      if (!tr || tr.dataset.slot === undefined) return;
      var slot = Number(tr.dataset.slot), cb = tr.cells[0].firstChild;
      if (e.target !== cb) cb.checked = !cb.checked;
      var on = cb.checked;
      var slots = e.shiftKey ? rangeSlots(shown, lastClick, slot) : [slot];
      slots.forEach(function (s) { if (on) selected.add(s); else selected.delete(s); });
      lastClick = slot;
      if (slots.length > 1) renderFiles();
      else { tr.classList.toggle("sel", on); updateSel(); }
    });
    tbody.addEventListener("mousedown", function (e) { if (e.shiftKey) e.preventDefault(); });
    $("all").addEventListener("change", function () {
      var on = this.checked;
      shown.forEach(function (f) { if (on) selected.add(f.slot); else selected.delete(f.slot); });
      renderFiles();
    });
    $("ftext").addEventListener("input", renderFiles);
    $("fgroup").addEventListener("change", renderFiles);

    function updateSel() {
      var n = selFiles().length;
      $("selinfo").textContent = n + " selected" + (selected.size > n ? " (" + (selected.size - n) + " hidden)" : "");
      $("all").checked = shown.length > 0 && shown.every(function (f) { return selected.has(f.slot); });
      ["assign", "up", "down", "delete"].forEach(function (id) { $(id).disabled = n === 0 || working; });
      $("rename").disabled = n !== 1 || working;
    }

    function selFiles() { return shown.filter(function (f) { return selected.has(f.slot); }); }

    /* Runs requests one after another; collects errors; reloads the list at the end. */
    function runAll(reqs) {
      working = true;
      updateSel();
      var errs = [];
      var chain = Promise.resolve();
      reqs.forEach(function (q) {
        chain = chain.then(function () {
          return api(q.method, q.path, q.form).then(function (r) {
            if (r.status < 200 || r.status > 299) errs.push(q.label + ": " + errText(r.status));
          });
        });
      });
      return chain.then(function () {
        working = false;
        showMsg(errs.length ? "Failed \u2013 " + errs.join("; ") : "");
        return reload();
      }).then(refresh);
    }

    $("assign").addEventListener("click", function () {
      var g = $("setgroup").value;
      runAll(selFiles().map(function (f) {
        return { method: "POST", path: "/api/files/" + f.slot, form: form({ group: g }), label: f.name };
      }));
    });

    /* Moves the selected files one position up (-1) or down (+1); selected files keep their order. */
    function move(dir) {
      var a = files.slice(), v = shown.slice(), reqs = [], n = v.length;
      var sel = new Set(selFiles().map(function (f) { return f.slot; }));
      function idx(f) { for (var j = 0; j < a.length; j++) if (a[j].slot === f.slot) return j; return -1; }
      var limit = dir < 0 ? 0 : n - 1;
      for (var k = 0; k < n; k++) {
        var i = dir < 0 ? k : n - 1 - k;
        if (!sel.has(v[i].slot)) continue;
        if (dir < 0 ? i > limit : i < limit) {
          /* swap with the visible neighbour: put x at the neighbour's position in the full list */
          var x = v[i], y = v[i + dir], iy = idx(y);
          v[i + dir] = x; v[i] = y;
          a.splice(idx(x), 1);
          a.splice(iy, 0, x);
          reqs.push({ method: "POST", path: "/api/files/" + x.slot, form: "pos=" + iy, label: x.name });
        } else {
          limit = i - dir;   /* blocked at the edge: the next one stops below/above it */
        }
      }
      if (reqs.length) runAll(reqs);
    }
    $("up").addEventListener("click", function () { move(-1); });
    $("down").addEventListener("click", function () { move(1); });

    $("rename").addEventListener("click", function () {
      var f = selFiles()[0];
      if (!f) return;
      var name = prompt("New name for \"" + f.name + "\":", f.name);
      if (name === null || name === f.name) return;
      name = name.trim();
      if (!name || name.indexOf("/") >= 0 || utf8len(name) > NAME_MAX) {
        showMsg("Invalid name (1\u2013" + NAME_MAX + " bytes, no \"/\")");
        return;
      }
      runAll([{ method: "POST", path: "/api/files/" + f.slot, form: form({ name: name }), label: f.name }]);
    });

    $("delete").addEventListener("click", function () {
      var l = selFiles();
      if (!l.length) return;
      var names = l.slice(0, 15).map(function (f) { return "  " + f.name; }).join("\n");
      if (l.length > 15) names += "\n  \u2026 and " + (l.length - 15) + " more";
      if (!confirm("Delete " + l.length + " file" + (l.length > 1 ? "s" : "") + "?\n\n" + names)) return;
      runAll(l.map(function (f) { return { method: "DELETE", path: "/api/files/" + f.slot, label: f.name }; }));
    });

    /* ---- upload: one file at a time, progress per file and total ---- */
    var queue = [], upActive = false, xhr = null, batchTotal = 0, batchDone = 0, batchCount = 0, batchIdx = 0, uploaded = [], claimed = [];

    function addFiles(list) {
      Array.prototype.forEach.call(list, function (file) {
        var shown = uploadName(file.name, function (x) {
          return claimed.indexOf(x) >= 0 || files.some(function (f) { return f.name === x; });
        });
        claimed.push(shown);
        var li = el("li"), bar = el("div", "bar"), state = el("span", "dim", "waiting");
        bar.appendChild(el("div"));
        li.appendChild(el("span", "", (shown !== file.name ? file.name + " → " + shown : file.name) + " (" + fmtSize(file.size) + ")"));
        li.appendChild(bar);
        li.appendChild(state);
        $("uplist").appendChild(li);
        queue.push({ file: file, name: shown, bar: bar.firstChild, state: state, group: $("upgroup").value });
        batchTotal += file.size;
        batchCount++;
      });
      if (!upActive) next();
      totals(0);
    }

    function totals(cur) {
      $("upbox").hidden = !upActive;
      setText($("t-upload"), upActive ? "Upload (" + Math.min(batchIdx + 1, batchCount) + "/" + batchCount + ")" : "Upload");
      var pct = batchTotal ? 100 * (batchDone + cur) / batchTotal : 0;
      $("upbar").firstChild.style.width = pct + "%";
      $("uptotal").textContent = fmtSize(batchDone + cur) + " / " + fmtSize(batchTotal) + ", " + queue.length +
        " waiting";
    }

    function finish(q, ok, text) {
      q.state.textContent = text;
      q.state.className = ok ? "ok" : "err";
      batchDone += q.file.size;
      batchIdx++;
      totals(0);
      if (ok) uploaded.push(q);
      next();
    }

    /* After the batch: put uploaded files into their target group (name -> slot via a fresh list). */
    function assignUploaded() {
      var list = uploaded.filter(function (q) { return q.group !== "0"; });
      uploaded = [];
      if (!list.length) return Promise.resolve();
      working = true;
      $("uptotal").textContent = "Assigning groups\u2026";
      return loadFiles().then(function (l) {
        var chain = Promise.resolve();
        list.forEach(function (q) {
          var f = l && l.filter(function (x) { return x.name === q.name; })[0];
          if (!f) { q.state.textContent = "group not set: " + (l ? "file not found" : "list could not be loaded"); q.state.className = "err"; return; }
          chain = chain.then(function () {
            return api("POST", "/api/files/" + f.slot, form({ group: q.group })).then(function (r) {
              if (r.status === 200) q.state.textContent = "done, " + groupName(Number(q.group));
              else { q.state.textContent = "done, group failed: " + errText(r.status); q.state.className = "err"; }
            });
          });
        });
        return chain;
      }).then(function () { working = false; });
    }

    /* ---- add station: PUT <name>.m3u with the URL, then the target group of the Upload tab ---- */
    $("stadd").addEventListener("click", function () {
      var n = $("stname").value.trim(), url = $("sturl").value.trim();
      if (!n) { showMsg("Station: enter a name"); return; }
      if (!/^https?:\/\/[^\s\u0000-\u001f\u007f]+$/i.test(url)) { showMsg("Station: enter a URL starting with http://"); return; }
      if (utf8len(url) > 2000) { showMsg("Station: URL too long (at most 2000 bytes)"); return; }
      if (upActive || working) { showMsg("Station: busy, try again"); return; }
      if (!/\.(m3u8?|pls)$/i.test(n)) n += ".m3u";
      var name = uploadName(n, function (x) { return files.some(function (f) { return f.name === x; }); });
      var grp = $("upgroup").value;
      showMsg("");
      working = true;
      api("PUT", "/api/files/" + encodeURIComponent(name), url + "\n", "text/plain").then(function (r) {
        if (r.status !== 200 && r.status !== 201) {
          showMsg("Adding station failed: " + (r.status === 415 ? "no usable http:// URL" : errText(r.status)));
          return;
        }
        $("stname").value = $("sturl").value = "";
        toast("Station added" + (/^https:/i.test(url) ? " (https cannot play yet)" : ""));
        if (grp === "0") return;
        return loadFiles().then(function (l) {
          var f = l && l.filter(function (x) { return x.name === name; })[0];
          if (!f) { showMsg("Station added, group not set"); return; }
          return api("POST", "/api/files/" + f.slot, form({ group: grp })).then(function (g) {
            if (g.status !== 200) showMsg("Station added, group failed: " + errText(g.status));
          });
        });
      }).then(function () { working = false; return reload(); }).then(refresh);
    });

    function next() {
      var q = queue.shift();
      if (!q) {
        assignUploaded().then(function () {
          if (queue.length) { next(); return; }
          upActive = false;
          batchTotal = batchDone = batchCount = batchIdx = 0;
          claimed = [];
          totals(0);
          reload().then(refresh);
        });
        return;
      }
      upActive = true;
      if (files.some(function (f) { return f.name === q.name; })) { finish(q, false, "exists"); return; }
      if (freeMb >= 0 && q.file.size > freeMb * 1048576) { finish(q, false, "not enough space"); return; }
      q.state.textContent = "uploading";
      totals(0);
      xhr = new XMLHttpRequest();
      xhr.open("PUT", "/api/files/" + encodeURIComponent(q.name));
      xhr.upload.onprogress = function (e) {
        var f = e.lengthComputable ? e.loaded / e.total : 0;
        q.bar.style.width = (100 * f) + "%";
        totals(f * q.file.size);
      };
      xhr.onload = function () {
        xhr = null;
        if (this.status === 201) { q.bar.style.width = "100%"; finish(q, true, "done"); }
        else finish(q, false, errText(this.status));
      };
      xhr.onerror = function () { xhr = null; finish(q, false, "network error"); };
      xhr.onabort = function () { xhr = null; finish(q, false, "cancelled"); };
      xhr.send(q.file);
    }

    $("cancel").addEventListener("click", function () {
      queue.forEach(function (q) { q.state.textContent = "cancelled"; q.state.className = "err"; });
      queue = [];
      if (xhr) xhr.abort();
    });
    $("pick").addEventListener("change", function () { addFiles(this.files); this.value = ""; });
    var drop = $("drop");
    ["dragenter", "dragover"].forEach(function (ev) {
      document.addEventListener(ev, function (e) { e.preventDefault(); drop.classList.add("over"); });
    });
    ["dragleave", "drop"].forEach(function (ev) {
      document.addEventListener(ev, function (e) {
        e.preventDefault();
        if (ev === "drop" || !e.relatedTarget) drop.classList.remove("over");
      });
    });
    document.addEventListener("drop", function (e) {
      if (e.dataTransfer && e.dataTransfer.files.length) addFiles(e.dataTransfer.files);
    });
    window.addEventListener("beforeunload", function (e) { if (upActive) { e.preventDefault(); e.returnValue = ""; } });

    /* ---- groups editor ---- */
    function renderGroups() {
      fillGroupSelect($("setgroup"), "(no group)");
      fillGroupSelect($("upgroup"), "No group");
      var fg = $("fgroup"), fv = fg.value || "all";
      fg.textContent = "";
      fg.appendChild(new Option("All groups", "all"));
      fg.appendChild(new Option("No group", "0"));
      for (var gi = 1; gi <= 4; gi++) fg.appendChild(new Option(groupName(gi), String(gi)));
      fg.value = fv;
      $("grpnone").hidden = groups.ok;
      $("rewind").disabled = $("rewsave").disabled = !groups.ok;
      var box = $("grps");
      box.textContent = "";
      if (!groups.ok) return;
      $("rewind").value = groups.rewind;
      for (var id = 1; id <= 4; id++) (function (id) {
        var g = groupInfo(id) || { name: "", color: "#888888" };
        var name = el("input"), col = el("input"), save = el("button", "", "Save");
        name.value = g.name;
        name.maxLength = GNAME_MAX;
        name.setAttribute("aria-label", "Name of group " + id);
        col.type = "color";
        col.value = g.color;
        col.setAttribute("aria-label", "Colour of group " + id);
        box.appendChild(el("span", "", "Group " + id));
        box.appendChild(name);
        box.appendChild(col);
        box.appendChild(save);
        save.addEventListener("click", function () {
          var n = name.value.trim();
          if (utf8len(n) > GNAME_MAX) { showMsg("Group name: at most " + GNAME_MAX + " bytes"); return; }
          api("POST", "/api/groups", form({ id: id, name: n, color: col.value })).then(function (r) {
            showMsg(r.status === 200 ? "" : "Saving group " + id + " failed: " + errText(r.status));
            if (r.status === 200) toast("Group " + id + " saved");
            return loadGroups();
          }).then(function () { renderGroups(); renderFiles(); });
        });
      })(id);
    }
    $("rewsave").addEventListener("click", function () {
      var v = Number($("rewind").value);
      if (!(v >= 0 && v <= 30) || Math.floor(v) !== v) { showMsg("Rewind: 0\u201330 s"); return; }
      api("POST", "/api/groups", "rewind=" + v).then(function (r) {
        showMsg(r.status === 200 ? "" : "Saving rewind failed: " + errText(r.status));
        if (r.status === 200) toast("Rewind saved");
      });
    });

    /* ---- tabs (active tab kept in location.hash) ---- */
    function showTab() {
      var name = location.hash.replace("#", "");
      if (["files", "upload", "groups"].indexOf(name) < 0) name = "files";
      ["files", "upload", "groups"].forEach(function (t) {
        $("tab-" + t).hidden = t !== name;
        $("t-" + t).setAttribute("aria-selected", t === name ? "true" : "false");
      });
    }
    document.querySelectorAll("[data-tab]").forEach(function (b) {
      b.addEventListener("click", function () { location.hash = b.dataset.tab; });
    });
    window.addEventListener("hashchange", showTab);
    showTab();

    updateSel();
    loadGroups().then(function () { renderGroups(); poll(refresh, function () { return upActive ? 3000 : 1000; }); });
  }

  if (document.body.dataset.page === "listener") listener();
  else if (document.body.dataset.page === "admin") admin();
})();
