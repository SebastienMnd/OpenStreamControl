export interface Env {
  DISCORD_CLIENT_ID?: string;
  DISCORD_CLIENT_SECRET?: string;
  TWITCH_CLIENT_ID?: string;
  TWITCH_CLIENT_SECRET?: string;
  SPOTIFY_CLIENT_ID?: string;
  SPOTIFY_CLIENT_SECRET?: string;
}

function jsonResp(data: unknown, status = 200): Response {
  return new Response(JSON.stringify(data), {
    status,
    headers: {
      "Content-Type": "application/json; charset=utf-8",
      "Cache-Control": "no-store",
      "Access-Control-Allow-Origin": "*",
      "Access-Control-Allow-Methods": "GET, POST, OPTIONS",
      "Access-Control-Allow-Headers": "Content-Type"
    }
  });
}

function htmlError(title: string, detail: string, status = 400): Response {
  const esc = (s: string) => s.replace(/[<>&"]/g, c => ({ "<": "&lt;", ">": "&gt;", "&": "&amp;", "\"": "&quot;" }[c] || c));
  return new Response(
    `<!DOCTYPE html><html lang="fr"><meta charset="utf-8"><title>${esc(title)}</title>` +
    `<body style="font-family:system-ui;background:#0b0d12;color:#eef1f7;display:grid;place-items:center;height:100vh;margin:0">` +
    `<div style="max-width:460px;background:#131724;border:1px solid #28304a;border-radius:14px;padding:24px;text-align:center">` +
    `<h2 style="margin:0 0 8px;color:#f87171">${esc(title)}</h2>` +
    `<p style="margin:0;color:#94a3b8;font-size:14px">${esc(detail)}</p></div></body></html>`,
    { status, headers: { "Content-Type": "text/html; charset=utf-8", "Cache-Control": "no-store" } }
  );
}

function parsePort(raw: string | null): number | null {
  if (!raw || !/^\d{4,5}$/.test(raw)) return null;
  const n = Number(raw);
  return (n >= 1024 && n <= 65535) ? n : null;
}

function encodeState(port: number, csrf: string): string {
  return btoa(JSON.stringify({ p: port, c: csrf })).replace(/\+/g, "-").replace(/\//g, "_").replace(/=+$/, "");
}

function decodeState(raw: string | null): { p: number; c: string } | null {
  if (!raw) return null;
  try {
    const b64 = raw.replace(/-/g, "+").replace(/_/g, "/");
    const parsed = JSON.parse(atob(b64));
    if (typeof parsed?.p === "number" && parsed.p >= 1024 && parsed.p <= 65535 && typeof parsed?.c === "string") {
      return { p: parsed.p, c: parsed.c };
    }
  } catch {}
  return null;
}

export default {
  async fetch(request: Request, env: Env): Promise<Response> {
    if (request.method === "OPTIONS") return jsonResp({}, 204);

    const url = new URL(request.url);
    const path = url.pathname.replace(/\/+$/, "") || "/";
    const origin = url.origin;

    // -------------------------------------------------------------------------
    // Health & Public Client IDs (never exposes any secret!)
    // -------------------------------------------------------------------------
    if (path === "/" || path === "/health") {
      return jsonResp({
        ok: true,
        service: "openstreamcontrol-oauth",
        providers: {
          discord: Boolean(env.DISCORD_CLIENT_ID && env.DISCORD_CLIENT_SECRET),
          twitch: Boolean(env.TWITCH_CLIENT_ID && env.TWITCH_CLIENT_SECRET),
          spotify: Boolean(env.SPOTIFY_CLIENT_ID && env.SPOTIFY_CLIENT_SECRET)
        },
        discordClientId: env.DISCORD_CLIENT_ID || ""
      });
    }

    // -------------------------------------------------------------------------
    // DISCORD — Local RPC IPC token exchange & refresh (same flow as Stream Deck)
    // -------------------------------------------------------------------------
    if (path === "/discord/config" && request.method === "GET") {
      if (!env.DISCORD_CLIENT_ID || !env.DISCORD_CLIENT_SECRET) {
        return jsonResp({ error: "Discord OAuth non configure sur le worker" }, 503);
      }
      return jsonResp({ clientId: env.DISCORD_CLIENT_ID });
    }

    if (path === "/discord/token" && request.method === "POST") {
      if (!env.DISCORD_CLIENT_ID || !env.DISCORD_CLIENT_SECRET) {
        return jsonResp({ error: "Discord OAuth non configure sur le worker" }, 503);
      }
      const body = await request.json<{ code?: string; refresh_token?: string }>().catch(() => ({}));
      const params = new URLSearchParams();
      params.set("client_id", env.DISCORD_CLIENT_ID);
      params.set("client_secret", env.DISCORD_CLIENT_SECRET);
      if (body.refresh_token) {
        params.set("grant_type", "refresh_token");
        params.set("refresh_token", body.refresh_token);
      } else if (body.code) {
        params.set("grant_type", "authorization_code");
        params.set("code", body.code);
        params.set("redirect_uri", "http://127.0.0.1");
      } else {
        return jsonResp({ error: "code ou refresh_token requis" }, 400);
      }

      const r = await fetch("https://discord.com/api/oauth2/token", {
        method: "POST",
        headers: { "Content-Type": "application/x-www-form-urlencoded" },
        body: params.toString()
      });
      const data = await r.json<Record<string, unknown>>().catch(() => ({}));
      if (!r.ok || !data.access_token) {
        return jsonResp({ error: "Echange Discord echoue", status: r.status, details: data }, r.status || 400);
      }
      return jsonResp({
        access_token: data.access_token,
        refresh_token: data.refresh_token || body.refresh_token || "",
        expires_in: data.expires_in || 604800,
        client_id: env.DISCORD_CLIENT_ID
      });
    }

    // -------------------------------------------------------------------------
    // TWITCH — 1-click Browser OAuth -> localhost loopback callback + refresh
    // -------------------------------------------------------------------------
    if (path === "/twitch/login" && request.method === "GET") {
      if (!env.TWITCH_CLIENT_ID || !env.TWITCH_CLIENT_SECRET) {
        return htmlError("Twitch non configuré", "Les secrets TWITCH_CLIENT_ID / TWITCH_CLIENT_SECRET ne sont pas définis sur le Worker.", 503);
      }
      const port = parsePort(url.searchParams.get("port"));
      const csrf = url.searchParams.get("state") || "";
      if (!port || !csrf) return htmlError("Paramètres invalides", "Port local ou state manquant.");

      const authUrl = new URL("https://id.twitch.tv/oauth2/authorize");
      authUrl.searchParams.set("client_id", env.TWITCH_CLIENT_ID);
      authUrl.searchParams.set("redirect_uri", `${origin}/twitch/callback`);
      authUrl.searchParams.set("response_type", "code");
      authUrl.searchParams.set("scope", "channel:manage:broadcast clips:edit channel:edit:commercial moderator:read:followers");
      authUrl.searchParams.set("state", encodeState(port, csrf));
      return Response.redirect(authUrl.toString(), 302);
    }

    if (path === "/twitch/callback" && request.method === "GET") {
      const st = decodeState(url.searchParams.get("state"));
      const code = url.searchParams.get("code");
      const err = url.searchParams.get("error");
      if (!st) return htmlError("Session invalide", "Le paramètre state OAuth est invalide.");
      if (err || !code) {
        return Response.redirect(`http://127.0.0.1:${st.p}/callback?provider=twitch&state=${encodeURIComponent(st.c)}&error=${encodeURIComponent(err || "cancelled")}`, 302);
      }

      const params = new URLSearchParams({
        client_id: env.TWITCH_CLIENT_ID || "",
        client_secret: env.TWITCH_CLIENT_SECRET || "",
        code,
        grant_type: "authorization_code",
        redirect_uri: `${origin}/twitch/callback`
      });
      const r = await fetch("https://id.twitch.tv/oauth2/token", {
        method: "POST",
        headers: { "Content-Type": "application/x-www-form-urlencoded" },
        body: params.toString()
      });
      const tok = await r.json<Record<string, unknown>>().catch(() => ({}));
      const accessToken = String(tok.access_token || "");
      const refreshToken = String(tok.refresh_token || "");
      if (!r.ok || !accessToken) {
        return Response.redirect(`http://127.0.0.1:${st.p}/callback?provider=twitch&state=${encodeURIComponent(st.c)}&error=token_exchange_failed`, 302);
      }

      // Auto-fetch broadcaster_id & channel login so user never types them!
      let broadcasterId = "";
      let channel = "";
      let displayName = "";
      try {
        const uRes = await fetch("https://api.twitch.tv/helix/users", {
          headers: {
            "Client-ID": env.TWITCH_CLIENT_ID || "",
            "Authorization": `Bearer ${accessToken}`
          }
        });
        const uJson = await uRes.json<{ data?: Array<{ id?: string; login?: string; display_name?: string }> }>();
        const u = uJson.data?.[0];
        if (u) {
          broadcasterId = u.id || "";
          channel = u.login || "";
          displayName = u.display_name || u.login || "";
        }
      } catch {}

      const cb = new URL(`http://127.0.0.1:${st.p}/callback`);
      cb.searchParams.set("provider", "twitch");
      cb.searchParams.set("state", st.c);
      cb.searchParams.set("access_token", accessToken);
      cb.searchParams.set("refresh_token", refreshToken);
      cb.searchParams.set("client_id", env.TWITCH_CLIENT_ID || "");
      cb.searchParams.set("broadcaster_id", broadcasterId);
      cb.searchParams.set("channel", channel);
      cb.searchParams.set("account", displayName);
      return Response.redirect(cb.toString(), 302);
    }

    if (path === "/twitch/refresh" && request.method === "POST") {
      if (!env.TWITCH_CLIENT_ID || !env.TWITCH_CLIENT_SECRET) {
        return jsonResp({ error: "Twitch OAuth non configure" }, 503);
      }
      const body = await request.json<{ refresh_token?: string }>().catch(() => ({}));
      if (!body.refresh_token) return jsonResp({ error: "refresh_token requis" }, 400);
      const params = new URLSearchParams({
        client_id: env.TWITCH_CLIENT_ID,
        client_secret: env.TWITCH_CLIENT_SECRET,
        grant_type: "refresh_token",
        refresh_token: body.refresh_token
      });
      const r = await fetch("https://id.twitch.tv/oauth2/token", {
        method: "POST",
        headers: { "Content-Type": "application/x-www-form-urlencoded" },
        body: params.toString()
      });
      const data = await r.json<Record<string, unknown>>().catch(() => ({}));
      if (!r.ok || !data.access_token) return jsonResp({ error: "Refresh Twitch echoue" }, r.status || 400);
      return jsonResp({
        access_token: data.access_token,
        refresh_token: data.refresh_token || body.refresh_token,
        expires_in: data.expires_in || 14400
      });
    }

    // -------------------------------------------------------------------------
    // SPOTIFY — 1-click Browser OAuth -> localhost loopback callback + refresh
    // -------------------------------------------------------------------------
    if (path === "/spotify/login" && request.method === "GET") {
      if (!env.SPOTIFY_CLIENT_ID || !env.SPOTIFY_CLIENT_SECRET) {
        return htmlError("Spotify non configuré", "Les secrets SPOTIFY_CLIENT_ID / SPOTIFY_CLIENT_SECRET ne sont pas définis sur le Worker.", 503);
      }
      const port = parsePort(url.searchParams.get("port"));
      const csrf = url.searchParams.get("state") || "";
      if (!port || !csrf) return htmlError("Paramètres invalides", "Port local ou state manquant.");

      const authUrl = new URL("https://accounts.spotify.com/authorize");
      authUrl.searchParams.set("client_id", env.SPOTIFY_CLIENT_ID);
      authUrl.searchParams.set("redirect_uri", `${origin}/spotify/callback`);
      authUrl.searchParams.set("response_type", "code");
      authUrl.searchParams.set("scope", "user-read-playback-state user-modify-playback-state user-library-modify user-read-private");
      authUrl.searchParams.set("state", encodeState(port, csrf));
      return Response.redirect(authUrl.toString(), 302);
    }

    if (path === "/spotify/callback" && request.method === "GET") {
      const st = decodeState(url.searchParams.get("state"));
      const code = url.searchParams.get("code");
      const err = url.searchParams.get("error");
      if (!st) return htmlError("Session invalide", "Le paramètre state OAuth est invalide.");
      if (err || !code) {
        return Response.redirect(`http://127.0.0.1:${st.p}/callback?provider=spotify&state=${encodeURIComponent(st.c)}&error=${encodeURIComponent(err || "cancelled")}`, 302);
      }

      const basic = btoa(`${env.SPOTIFY_CLIENT_ID || ""}:${env.SPOTIFY_CLIENT_SECRET || ""}`);
      const params = new URLSearchParams({
        grant_type: "authorization_code",
        code,
        redirect_uri: `${origin}/spotify/callback`
      });
      const r = await fetch("https://accounts.spotify.com/api/token", {
        method: "POST",
        headers: {
          "Content-Type": "application/x-www-form-urlencoded",
          "Authorization": `Basic ${basic}`
        },
        body: params.toString()
      });
      const tok = await r.json<Record<string, unknown>>().catch(() => ({}));
      const accessToken = String(tok.access_token || "");
      const refreshToken = String(tok.refresh_token || "");
      if (!r.ok || !accessToken) {
        return Response.redirect(`http://127.0.0.1:${st.p}/callback?provider=spotify&state=${encodeURIComponent(st.c)}&error=token_exchange_failed`, 302);
      }

      let displayName = "";
      try {
        const meRes = await fetch("https://api.spotify.com/v1/me", {
          headers: { "Authorization": `Bearer ${accessToken}` }
        });
        const me = await meRes.json<{ display_name?: string; id?: string }>();
        displayName = me.display_name || me.id || "";
      } catch {}

      const cb = new URL(`http://127.0.0.1:${st.p}/callback`);
      cb.searchParams.set("provider", "spotify");
      cb.searchParams.set("state", st.c);
      cb.searchParams.set("access_token", accessToken);
      cb.searchParams.set("refresh_token", refreshToken);
      cb.searchParams.set("account", displayName);
      return Response.redirect(cb.toString(), 302);
    }

    if (path === "/spotify/refresh" && request.method === "POST") {
      if (!env.SPOTIFY_CLIENT_ID || !env.SPOTIFY_CLIENT_SECRET) {
        return jsonResp({ error: "Spotify OAuth non configure" }, 503);
      }
      const body = await request.json<{ refresh_token?: string }>().catch(() => ({}));
      if (!body.refresh_token) return jsonResp({ error: "refresh_token requis" }, 400);
      const basic = btoa(`${env.SPOTIFY_CLIENT_ID}:${env.SPOTIFY_CLIENT_SECRET}`);
      const params = new URLSearchParams({
        grant_type: "refresh_token",
        refresh_token: body.refresh_token
      });
      const r = await fetch("https://accounts.spotify.com/api/token", {
        method: "POST",
        headers: {
          "Content-Type": "application/x-www-form-urlencoded",
          "Authorization": `Basic ${basic}`
        },
        body: params.toString()
      });
      const data = await r.json<Record<string, unknown>>().catch(() => ({}));
      if (!r.ok || !data.access_token) return jsonResp({ error: "Refresh Spotify echoue" }, r.status || 400);
      return jsonResp({
        access_token: data.access_token,
        refresh_token: data.refresh_token || body.refresh_token,
        expires_in: data.expires_in || 3600
      });
    }

    return jsonResp({ error: "Route inconnue" }, 404);
  }
};
