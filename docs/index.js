/* smart-http v0.2.5 — Vanilla JS (<15 KB) */
(() => {
  "use strict";
  const root = document.documentElement;
  const zh = root.dataset.defaultLang === "zh" || root.lang.toLowerCase().startsWith("zh");
  const $ = (id) => document.getElementById(id);

  const themeBtn = $("themeBtn");
  if (themeBtn) {
    themeBtn.addEventListener("click", () => {
      const next = root.dataset.theme === "dark" ? "light" : "dark";
      root.dataset.theme = next;
      try { localStorage.setItem("lin-doc-theme", next); } catch {}
    });
  }
  const menuBtn = $("menuBtn");
  const mainNav = $("mainNav");
  if (menuBtn && mainNav) {
    menuBtn.addEventListener("click", () => {
      menuBtn.setAttribute("aria-expanded", String(mainNav.classList.toggle("open")));
    });
    mainNav.querySelectorAll("a").forEach((a) => a.addEventListener("click", () => {
      mainNav.classList.remove("open");
      menuBtn.setAttribute("aria-expanded", "false");
    }));
  }

  const toastEl = $("toast");
  let tt = null;
  function toast(msg) {
    if (!toastEl) return;
    toastEl.textContent = msg;
    toastEl.classList.add("show");
    clearTimeout(tt);
    tt = setTimeout(() => toastEl.classList.remove("show"), 1800);
  }
  async function copy(text, btn) {
    try { await navigator.clipboard.writeText(text); } catch {
      const ta = document.createElement("textarea");
      ta.value = text;
      ta.style.cssText = "position:fixed;opacity:0";
      document.body.appendChild(ta);
      ta.select();
      document.execCommand("copy");
      ta.remove();
    }
    if (btn) {
      btn.classList.add("copied");
      setTimeout(() => btn.classList.remove("copied"), 1400);
    }
    toast(zh ? "已复制" : "Copied");
  }
  document.querySelectorAll("[data-copy]").forEach((b) =>
    b.addEventListener("click", () => copy(b.getAttribute("data-copy") || "", b))
  );

  const HERO = {
    quickstart: [
      zh ? "明文 HTTP/1.1 · 6.0 MiB macOS / 2.4 MiB Linux ELF" : "Plaintext HTTP/1.1 · 6.0 MiB macOS / 2.4 MiB Linux ELF",
      'import smart_http\n\npub fun Main() {\n\tvar router = smart_http.RadixRouter.New()\n\t_ = router.Get("/ping", (var ctx) => ctx.Text(200, "pong"))\n\t_ = router.Get("/users/:id", (var ctx) => {\n\t\tctx.Json(200, "{\\"id\\":\\"" + (ctx.Param("id") ?? "") + "\\"}")\n\t})\n\tvar server = smart_http.SmartHttpServer.FromRouter(\n\t\tsmart_http.HttpServerConfig.Default(), router,\n\t)\n\t_ = server.Listen("127.0.0.1", 8080u16)\n\t_ = server.Serve()\n}'
    ],
    tls: [
      zh ? 'features = ["with-tls"] · TLS 1.3 + 双向 mTLS' : 'features = ["with-tls"] · TLS 1.3 + mTLS',
      'import smart_http\nimport tls\n\npub fun ServeHttps(router: smart_http.RadixRouter) {\n\tmatch tls.TlsServerConfig.SelfSignedEd25519("localhost", ["localhost"], ["127.0.0.1"]) {\n\t\t.Ok(cfg) => {\n\t\t\tvar srv = smart_http.SmartHttpServer.FromRouter(\n\t\t\t\tsmart_http.HttpServerConfig.Default(), router,\n\t\t\t).WithTls(cfg)\n\t\t\t_ = srv.Listen("127.0.0.1", 8443u16)\n\t\t\t_ = srv.Serve()\n\t\t}\n\t\t.Err(_) => {}\n\t}\n}'
    ],
    tlcp: [
      zh ? 'features = ["with-tls", "with-tlcp"] · GM/T 0024 SM2 双证书' : 'features = ["with-tls", "with-tlcp"] · GM/T 0024 SM2 dual-cert',
      'import smart_http\nimport tlcp\n\npub fun ServeTlcp(router: smart_http.RadixRouter, tlcpCfg: tlcp.TlcpServerConfig) {\n\tvar srv = smart_http.SmartHttpServer.FromRouter(\n\t\tsmart_http.HttpServerConfig.Default(), router,\n\t).WithTlcp(tlcpCfg)\n\t_ = srv.Listen("127.0.0.1", 8443u16)\n\t_ = srv.Serve()\n}'
    ],
    stream: [
      zh ? "门禁 2 · O(chunk) 有界流式体与零泄漏复用" : "Gate 2 · O(chunk) streaming + zero-leak reuse",
      'import smart_http\n\npub fun ServeUploads() {\n\tvar cfg = smart_http.HttpServerConfig.Default()\n\tcfg.limits.maxBodyBytes = 10_485_760\n\tcfg.limits.maxDrainBytes = 65_536\n\tvar srv = smart_http.SmartHttpServer.New(cfg, (var ctx) => ctx.Text(200, "ok"))\n\t\t.WithStreamBodyHandler((var ctx, ev) => match ev {\n\t\t\t.Head => {}\n\t\t\t.Chunk(chunk) => { _ = chunk.Len() }\n\t\t\t.End => ctx.Text(200, "streamed")\n\t\t})\n\t_ = srv.Listen("127.0.0.1", 8080u16)\n\t_ = srv.Serve()\n}'
    ]
  };

  const heroTabs = $("heroTabs");
  const heroCode = $("heroCode");
  if (heroTabs && heroCode) {
    heroTabs.querySelectorAll("[data-hero-tab]").forEach((t) => t.addEventListener("click", () => {
      const it = HERO[t.getAttribute("data-hero-tab")];
      if (!it) return;
      heroTabs.querySelectorAll("[data-hero-tab]").forEach((b) => {
        b.classList.toggle("active", b === t);
        b.setAttribute("aria-selected", String(b === t));
      });
      heroCode.querySelector("code").textContent = it[1];
      if ($("heroFootTag")) $("heroFootTag").textContent = it[0];
    }));
  }
  if ($("heroCopyBtn") && heroCode) {
    $("heroCopyBtn").addEventListener("click", () => copy(heroCode.textContent || "", $("heroCopyBtn")));
  }

  const benchTabs = $("benchTabs");
  if (benchTabs) {
    benchTabs.querySelectorAll("[data-bench-tab]").forEach((b) => b.addEventListener("click", () => {
      const k = b.getAttribute("data-bench-tab");
      benchTabs.querySelectorAll("[data-bench-tab]").forEach((x) => {
        x.classList.toggle("active", x === b);
        x.setAttribute("aria-selected", String(x === b));
      });
      document.querySelectorAll("[data-bench-panel]").forEach((p) => {
        p.hidden = p.getAttribute("data-bench-panel") !== k;
      });
    }));
  }

  const sim = $("simulator");
  if (!sim) return;

  const SC = {
    ping: {
      w: "GET /ping HTTP/1.1\\r\\nHost: api.example.local\\r\\nConnection: keep-alive\\r\\n\\r\\n",
      h: 64, b: 0,
      f: (_l, ka) => [
        1, "200 OK", "ParseHeadResult.Complete(64, BodyFraming.None, true)",
        ka === 0 ? "keep-alive (unlimited · p=1 zero-delay / p=16 batch)" : `keep-alive (cap ${ka} · p=16 batch)`,
        "0 B/op · 0 allocs · ByteTree 104.9 ns · Reset 0 B",
        zh ? "通过 128 位 SIMD 扫描，104.9 ns 命中冻结 @NoGC ByteTree 且 0 分配；p=1 零延迟刷写，p=16 合并批写。"
           : "Passes 128-bit SIMD scan, hits @NoGC ByteTree in 104.9 ns (0 allocs); zero-delay p=1 flush or p=16 coalesced batch."
      ]
    },
    post_cl: {
      w: "POST /users/42 HTTP/1.1\\r\\nHost: api.example.local\\r\\nAuthorization: Bearer ***\\r\\nContent-Length: 28\\r\\n\\r\\n{\"role\":\"admin\",\"ok\":true}  ",
      h: 106, b: 28,
      f: (l) => 28 > l.b
        ? [0, "413 Payload Too Large", "HttpErrorKind.PayloadTooLarge", "Connection: close", "ZeroizeBytes(rawHead)", zh ? "超出 maxBodyBytes。" : "Exceeds maxBodyBytes."]
        : [1, "200 OK", "ParseHeadResult.Complete(106, BodyFraming.ContentLength(28), true)", "keep-alive (unread <= maxDrainBytes 65_536)", "ZeroizeBytes(rawHead + bodyBuf) via VolatileWrite · 0 leak",
           zh ? "单一合法 CL 通过校验；敏感头 Authorization 触发复用前对齐 VolatileWrite 清零。"
              : "Single Content-Length passes RFC 9112; Authorization triggers aligned VolatileWrite zeroization on Reset()."]
    },
    chunked: {
      w: "POST /upload HTTP/1.1\\r\\nHost: api.example.local\\r\\nTransfer-Encoding: chunked\\r\\n\\r\\n10\\r\\n0123456789abcdef\\r\\n0\\r\\nX-Checksum: ok\\r\\n\\r\\n",
      h: 76, b: 16,
      f: () => [
        1, "200 OK", "ParseHeadResult.Complete(76, BodyFraming.Chunked, true)",
        "keep-alive (trailers <= 16 / 4_096 B)",
        "O(chunk) StreamBodyEvent.Chunk(Slice[U8]) · bounded RAM",
        zh ? "增量 BodyDecoder 流式交付有界切片，限制分块扩展 <= 256 B 并禁止 Trailer 注入分帧头。"
           : "Incremental BodyDecoder streams bounded slices, caps chunk extensions at 256 B, and rejects framing trailers."
      ]
    },
    te_cl: {
      w: "POST /admin HTTP/1.1\\r\\nHost: api.example.local\\r\\nTransfer-Encoding: chunked\\r\\nContent-Length: 12\\r\\n\\r\\n0\\r\\n\\r\\nGET /x HTTP/1.1",
      h: 96, b: 12,
      f: () => [
        0, "400 Bad Request", "HttpErrorKind.SmugglingRejected",
        "Connection: close (fail-closed)",
        "rawHeaders cleared · RequestCtx zeroized before release",
        zh ? "门禁 1 按 RFC 9112 §6.3 拦截冲突的 Content-Length + Transfer-Encoding 并强制关闭连接。"
           : "Gate 1 rejects conflicting Content-Length + Transfer-Encoding (RFC 9112 §6.3) and forces Connection: close."
      ]
    },
    dup_cl: {
      w: "POST /transfer HTTP/1.1\\r\\nHost: api.example.local\\r\\nContent-Length: 10\\r\\nContent-Length: 24\\r\\n\\r\\n{\"amt\":99}",
      h: 92, b: 24,
      f: () => [
        0, "400 Bad Request", "HttpErrorKind.SmugglingRejected",
        "Connection: close (duplicate CL blocked)",
        "rawHeaders cleared · 0 B leaked across pool",
        zh ? "门禁 1 拒绝全部重复或逗号拼接 Content-Length，杜绝代理与后端分帧歧义。"
           : "Gate 1 rejects all duplicate or comma-separated Content-Length headers, preventing framing desync."
      ]
    },
    hdr_431: {
      w: "GET /search HTTP/1.1\\r\\nHost: api.example.local\\r\\nX-Pad-001: AAAA... [72,000 B header block] ...\\r\\n\\r\\n",
      h: 72000, b: 0,
      f: (l) => 72000 > l.h
        ? [0, "431 Request Header Fields Too Large", "HttpErrorKind.HeadersTooLarge", "Connection: close (pre-delimiter slowloris cap)", `Stopped at byte ${l.h} · bounded buffer`,
           zh ? `请求头（72,000 B）超出 maxHeaderBytes（${l.h} B），\\r\\n\\r\\n 闭合前即返回 431。`
              : `Header block (72,000 B) exceeds maxHeaderBytes (${l.h} B); aborted pre-delimiter with 431 + Connection: close.`]
        : [1, "200 OK", "ParseHeadResult.Complete(72000, BodyFraming.None, true)", "keep-alive (within raised limit)", "Oversized rawHead released on Reset()",
           zh ? `在调高的 maxHeaderBytes（${l.h} B）内放行；复位时释放超大底层数组。`
              : `Allowed under raised maxHeaderBytes (${l.h} B); oversized backing array released on Reset().`]
    },
    body_413: {
      w: "POST /ingest HTTP/1.1\\r\\nHost: api.example.local\\r\\nContent-Length: 16777216\\r\\n\\r\\n<16 MiB payload>",
      h: 74, b: 16777216,
      f: (l) => 16777216 > l.b
        ? [0, "413 Payload Too Large", "HttpErrorKind.PayloadTooLarge", "Connection: close (head parser reject)", "0 body bytes allocated · ctx reused cleanly",
           zh ? `16 MiB 超出 maxBodyBytes（${Math.round(l.b / 1048576)} MiB），解析头阶段零分配返回 413。`
              : `16 MiB exceeds maxBodyBytes (${Math.round(l.b / 1048576)} MiB); rejected in head parser with 0 body allocs.`]
        : [1, "200 OK", "ParseHeadResult.Complete(74, BodyFraming.ContentLength(16777216), true)", "keep-alive (StreamBodyHandlerFn)", "O(chunk) streaming · maxBufferedBodyBytes enforced",
           zh ? `处于调高的 maxBodyBytes（${Math.round(l.b / 1048576)} MiB）内，建议配合 WithStreamBodyHandler。`
              : `Within raised maxBodyBytes (${Math.round(l.b / 1048576)} MiB); use WithStreamBodyHandler for O(chunk) RAM.`]
    },
    crlf: {
      w: "GET /login HTTP/1.1\\r\\nHost: api.example.local\\r\\nX-Inject: ok\\nSet-Cookie: sid=evil\\r\\n\\r\\n",
      h: 84, b: 0,
      f: () => [
        0, "400 Bad Request", "HttpErrorKind.SmugglingRejected (bare LF)",
        "Connection: close (SIMD U8x16 scanner)",
        "IsSafeOutboundHeader also blocks response splitting",
        zh ? "单遍扫描器立即拒绝裸 LF / 裸 CR / NUL / obs-fold，出站同样强制 CRLF 响应拆分防护。"
           : "Fused scanner rejects bare LF / bare CR / NUL / obs-fold; outbound headers also enforce IsSafeOutboundHeader."
      ]
    }
  };

  const st = { sc: "te_cl", h: 65536, b: 10485760, ka: 0, prof: "plain" };

  function render() {
    const s = SC[st.sc] || SC.te_cl;
    const [ok, status, kind, conn, ctx, exp] = s.f({ h: st.h, b: st.b }, st.ka);
    $("simWire").textContent = s.w;
    const badge = $("simBadge");
    badge.className = "verdict-badge " + (ok ? "allow" : "block");
    badge.textContent = (ok ? "PASS · " : "BLOCKED · ") + status;
    $("simMeta").textContent = `head=${s.h} B | body=${s.b} B | maxKA=${st.ka === 0 ? "unlimited" : st.ka}`;
    $("simKind").textContent = kind;
    $("simConn").textContent = conn;
    $("simCtx").textContent = ctx;
    $("simExplain").textContent = exp;

    const feat = st.prof === "tls" ? ', features = ["with-tls"]' : st.prof === "tlcp" ? ', features = ["with-tls", "with-tlcp"]' : "";
    const hook = st.prof === "tls" ? "\n\t// .WithTls(tlsCfg)" : st.prof === "tlcp" ? "\n\t// .WithTlcp(tlcpCfg)" : "";
    $("simSnippet").textContent = `# lin.toml\n[dependencies]\nsmart_http = { pkg = "lin-community/smart-http", version = "^0.2.5"${feat} }\n\n# HttpServerConfig\nvar cfg = smart_http.HttpServerConfig.Default()\ncfg.limits.maxHeaderBytes = ${st.h}\ncfg.limits.maxBodyBytes = ${st.b}\ncfg.maxKeepAliveRequests = ${st.ka}\nvar srv = smart_http.SmartHttpServer.FromRouter(cfg, router)${hook}\n\n# Run\nlin run --opt speed`;
  }

  sim.querySelectorAll("[data-scenario]").forEach((b) => b.addEventListener("click", () => {
    st.sc = b.getAttribute("data-scenario");
    sim.querySelectorAll("[data-scenario]").forEach((x) => x.classList.toggle("active", x === b));
    render();
  }));
  sim.querySelectorAll("[data-profile]").forEach((b) => b.addEventListener("click", () => {
    st.prof = b.getAttribute("data-profile");
    sim.querySelectorAll("[data-profile]").forEach((x) => x.classList.toggle("active", x === b));
    render();
  }));
  $("selMaxHeader").addEventListener("change", (e) => { st.h = Number(e.target.value); render(); });
  $("selMaxBody").addEventListener("change", (e) => { st.b = Number(e.target.value); render(); });
  $("selMaxKa").addEventListener("change", (e) => { st.ka = Number(e.target.value); render(); });
  if ($("simCopyBtn")) $("simCopyBtn").addEventListener("click", () => copy($("simSnippet").textContent || "", $("simCopyBtn")));
  render();
})();
