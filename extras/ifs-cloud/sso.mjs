// Keycloak sign-in for the IFS Cloud REST API.
//
// The plugin has its own IAM client in IFS (Settings > IFS Cloud > Sign-in
// client; CCI_ProjectNotes by default): a public client with PKCE S256 and the
// redirect URI http://127.0.0.1/callback. The browser comes back to a port the
// system picks, so nothing else holding a port can break the sign-in.
//
// IFS gives this client no offline tokens, so the refresh token lives only as
// long as the SSO session (2 hours idle). While signed in, a keep-alive
// refreshes every 30 minutes so the session does not idle out. The tokens are
// kept in the system's credential store, tagged with the client and server
// they belong to.
import { auth, http, log, secrets, settings, timers, ui } from "projectnotes";

export const DEFAULT_CLIENT_ID = "CCI_ProjectNotes";
export const DEFAULT_IDP_HINT = "AzureIDP";
const REDIRECT_URI = "http://127.0.0.1/callback";   // no port: Project Notes picks a free one
const TOKEN_ACCOUNT = "sso-token";
const CACHE_FORMAT = 2;
const COOLDOWN_MS = 3600 * 1000;   // after a failed browser sign-in, wait an hour before opening another
const KEEP_ALIVE_MINUTES = 30;

let endpoints = null;       // { authorize, token, revoke }
let session = null;         // { access_token, expires_at, refresh_token, refresh_expires_at }
let currentUser = null;
let cooldownUntil = 0;
let keepAliveTimer = null;
let endedReported = false;
let queue = Promise.resolve();

export function ifsUrl() { return String(settings.get("URL", "") || "").trim().replace(/\/+$/, ""); }
function realm() { return String(settings.get("Realm", "") || "").trim() || "cciprod"; }
export function clientId() { return String(settings.get("ClientId", "") || "").trim() || DEFAULT_CLIENT_ID; }
function idpHint() { return String(settings.get("IdpHint", "") || "").trim(); }
function offlineAccess() { return String(settings.get("OfflineAccess", "") || "").toLowerCase() === "true"; }
function serverKey() { return ifsUrl() + "|" + realm(); }
function now() { return Date.now() / 1000; }

export function user() { return currentUser; }
export function keepAliveRunning() { return keepAliveTimer !== null; }

// Troubleshooting trace, written to the console log. Never pass it a token or
// password; describe them with tokenInfo() instead.
export function trace(area, message) { console.log("[trace " + area + "] " + message); }
function tokenInfo(value) { return value ? "present (" + String(value).length + " chars)" : "missing"; }
function secondsLeft(at) { return Math.round((Number(at) || 0) - now()) + "s"; }

// Forgets the sign-in held in memory, e.g. when the server or client changes.
// The saved sign-in is kept; it is ignored unless it matches the new settings.
export function reset() {
    stopKeepAlive();
    endpoints = null;
    session = null;
    currentUser = null;
    cooldownUntil = 0;
    endedReported = false;
}

// ── coroutines and the sign-in lock ─────────────────────────────────────────

function settle(value) {
    return value && typeof value.next === "function" && typeof value.throw === "function" ? run(value) : Promise.resolve(value);
}
function run(gen) {
    return new Promise(function (resolve, reject) {
        function step(method, arg) {
            let r;
            try { r = gen[method](arg); } catch (e) { reject(e); return; }
            if (r.done) { resolve(r.value); return; }
            settle(r.value).then(function (v) { step("next", v); }, function (e) { step("throw", e); });
        }
        step("next", undefined);
    });
}

// Runs one sign-in step at a time, so the background sync, the keep-alive and
// a menu never refresh at once. A refresh token can be used only once, so two
// overlapping refreshes would end the session.
function exclusive(makeGenerator) {
    const result = queue.then(function () { return run(makeGenerator()); });
    queue = result.then(function () {}, function () {});
    return result;
}

// ── helpers ─────────────────────────────────────────────────────────────────

function formEncode(values) {
    return Object.keys(values).map(k => encodeURIComponent(k) + "=" + encodeURIComponent(values[k])).join("&");
}

function queryParams(url) {
    const out = {};
    const query = String(url).split("#")[0].split("?")[1] || "";
    query.split("&").forEach(function (pair) {
        if (!pair) return;
        const i = pair.indexOf("=");
        const key = decodeURIComponent((i < 0 ? pair : pair.slice(0, i)).replace(/\+/g, " "));
        out[key] = i < 0 ? "" : decodeURIComponent(pair.slice(i + 1).replace(/\+/g, " "));
    });
    return out;
}

function base64UrlDecode(text) {
    const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const clean = String(text).replace(/-/g, "+").replace(/_/g, "/").replace(/[^A-Za-z0-9+/]/g, "");
    let bits = 0, value = 0, bytes = [];
    for (let i = 0; i < clean.length; ++i) {
        value = (value << 6) | alphabet.indexOf(clean[i]);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push((value >> bits) & 0xff);
        }
    }
    // UTF-8 bytes to a string.
    return decodeURIComponent(bytes.map(b => "%" + ("0" + b.toString(16)).slice(-2)).join(""));
}

function randomState() {
    let s = "";
    for (let i = 0; i < 32; ++i) s += Math.floor(Math.random() * 16).toString(16);
    return s;
}

function scope() { return offlineAccess() ? "openid offline_access" : "openid"; }

// ── the saved sign-in ───────────────────────────────────────────────────────

// The saved sign-in, or null. One saved by an older version of the plugin
// (another client, no format) or for another server or client counts as no
// sign-in, so the user signs in once after the change.
function* readCache() {
    let text = null;
    try {
        text = yield secrets.get(TOKEN_ACCOUNT);
    } catch (e) {
        trace("sso", "could not read the saved sign-in: " + e.message);
        return null;
    }
    let saved = null;
    try { saved = JSON.parse(text || "null"); } catch (e) { saved = null; }
    if (!saved) return null;
    if (saved.format !== CACHE_FORMAT || saved.client_id !== clientId() || saved.server !== serverKey()) {
        trace("sso", "ignoring a saved sign-in for another client or server (format " + saved.format + ")");
        return null;
    }
    trace("sso", "saved access token " + tokenInfo(saved.access_token) + ", expires in " + secondsLeft(saved.expires_at)
          + "; saved refresh token " + tokenInfo(saved.refresh_token));
    return saved;
}

function* writeCache() {
    // Only what readCache() needs; the id token would only make it bigger.
    const text = JSON.stringify({
        format: CACHE_FORMAT, client_id: clientId(), server: serverKey(),
        access_token: session.access_token, expires_at: session.expires_at,
        refresh_token: session.refresh_token, refresh_expires_at: session.refresh_expires_at,
    });
    try {
        yield secrets.set(TOKEN_ACCOUNT, text);
        trace("sso", "saved the sign-in to the credential store (" + text.length + " chars)");
    } catch (e) {
        log.warn("Could not save the IFS sign-in; it lasts until Project Notes closes: " + e.message);
    }
}

function* clearCache() {
    try {
        yield secrets.remove(TOKEN_ACCOUNT);
    } catch (e) {
        log.warn("Could not remove the saved IFS sign-in: " + e.message);
    }
}

// ── Keycloak ────────────────────────────────────────────────────────────────

function* discover() {
    const url = ifsUrl() + "/auth/realms/" + encodeURIComponent(realm()) + "/.well-known/openid-configuration";
    trace("sso", "discovering sign-in endpoints at " + url);
    try {
        const response = yield http.fetch(url, { timeoutSeconds: 30 });
        trace("sso", "discovery answered " + response.status);
        if (!response.ok) {
            log.warn("Could not read the IFS sign-in configuration (" + response.status + ") from " + url);
            return false;
        }
        const config = yield response.json();
        if (!config.authorization_endpoint || !config.token_endpoint) {
            log.warn("The IFS sign-in configuration has no authorization or token endpoint.");
            return false;
        }
        endpoints = { authorize: config.authorization_endpoint, token: config.token_endpoint,
                      revoke: config.revocation_endpoint || null };
        trace("sso", "token endpoint " + endpoints.token);
        return true;
    } catch (e) {
        log.warn("Cannot reach IFS Cloud at " + ifsUrl() + ": " + e.message);
        return false;
    }
}

// Asks the token endpoint for a token. Returns { token } on success,
// { ended: true } when the sign-in server says the grant is no longer valid
// (the session ended, or the token was revoked), and null on any other
// failure, such as IFS being unreachable.
function* requestToken(form) {
    trace("sso", "token request: " + form.grant_type);
    let response;
    try {
        response = yield http.fetch(endpoints.token, {
            method: "POST",
            headers: { "Content-Type": "application/x-www-form-urlencoded" },
            body: formEncode(form),
            timeoutSeconds: 60,
        });
    } catch (e) {
        log.warn("IFS token request failed: " + e.message);
        return null;
    }
    trace("sso", "token request answered " + response.status);
    if (!response.ok) {
        const text = yield response.text();
        let error = "";
        try { error = String(JSON.parse(text).error || ""); } catch (e) { error = ""; }
        log.warn("IFS token request failed (" + response.status + "): " + text);
        return error === "invalid_grant" ? { ended: true } : null;
    }
    const token = yield response.json();
    trace("sso", "received access token " + tokenInfo(token.access_token) + ", expires_in " + token.expires_in
          + "s; refresh token " + tokenInfo(token.refresh_token) + ", refresh_expires_in " + token.refresh_expires_in
          + "s; scope " + JSON.stringify(token.scope));
    // Refresh tokens rotate. A refresh that does not send a new one keeps the old.
    if (!token.refresh_token && form.refresh_token) {
        trace("sso", "no new refresh token; keeping the old one");
        token.refresh_token = form.refresh_token;
    }
    session = {
        access_token: token.access_token,
        expires_at: now() + (Number(token.expires_in) || 300) - 10,
        refresh_token: token.refresh_token || null,
        refresh_expires_at: token.refresh_expires_in ? now() + Number(token.refresh_expires_in) : null,
    };
    endedReported = false;
    yield writeCache();
    return { token: session.access_token };
}

function* refresh(refreshToken) {
    return yield requestToken({ grant_type: "refresh_token", refresh_token: refreshToken, client_id: clientId() });
}

// The IFS identity of the signed-in user, from the token's e-mail address.
function* lookupUser() {
    let email = "";
    try {
        email = String(JSON.parse(base64UrlDecode(session.access_token.split(".")[1])).preferred_username || "");
    } catch (e) {
        log.warn("Could not read the IFS access token: " + e.message);
    }
    const url = ifsUrl() + "/main/ifsapplications/projection/v1/UserRelatedData.svc/Reference_FndUser?$filter="
        + encodeURIComponent("WebUser eq '" + email.toUpperCase().replace(/'/g, "''") + "'") + "&$select=Identity,WebUser";
    try {
        const response = yield http.fetch(url, { auth: { type: "bearer", token: session.access_token }, timeoutSeconds: 60 });
        trace("sso", "user lookup for " + email + " answered " + response.status);
        if (response.ok) {
            const users = (yield response.json()).value || [];
            currentUser = users.length ? users[0].Identity : null;
            trace("sso", "IFS user is " + currentUser);
        } else {
            log.info("IFS user lookup failed (" + response.status + "); using the sign-in name.");
            currentUser = email ? email.toUpperCase() : null;
        }
    } catch (e) {
        log.warn("IFS user lookup failed: " + e.message);
        currentUser = null;
    }
}

function* signedIn() {
    if (!currentUser) yield lookupUser();
    startKeepAlive();
    return session.access_token;
}

// The browser step: Keycloak, or with an identity provider hint straight to
// Microsoft. Returns the access token, or null.
function* browserSignIn() {
    if (Date.now() < cooldownUntil) {
        log.info("IFS browser sign-in is paused until " + new Date(cooldownUntil).toLocaleTimeString() + ".");
        return null;
    }
    trace("sso", "opening the browser sign-in for client " + clientId() + (idpHint() ? ", identity provider " + idpHint() : ""));
    const state = randomState();
    const query = { response_type: "code", client_id: clientId(), scope: scope(), state: state };
    if (idpHint()) query.kc_idp_hint = idpHint();
    let result;
    try {
        result = yield auth.browserSignIn({ url: endpoints.authorize + "?" + formEncode(query), redirectUri: REDIRECT_URI,
                                            pkce: true, timeoutSeconds: 120, serviceName: "IFS" });
    } catch (e) {
        cooldownUntil = Date.now() + COOLDOWN_MS;
        log.warn("IFS browser sign-in did not finish: " + e.message);
        return null;
    }
    const params = queryParams(result.url);
    trace("sso", "browser sign-in returned to " + result.redirectUri + "; code " + tokenInfo(params.code)
          + ", state " + (params.state === state ? "matches" : "differs"));
    if (params.error) {
        cooldownUntil = Date.now() + COOLDOWN_MS;
        log.warn("IFS sign-in failed: " + params.error + (params.error_description ? " (" + params.error_description + ")" : ""));
        return null;
    }
    if (params.state !== state || !params.code) {
        cooldownUntil = Date.now() + COOLDOWN_MS;
        log.warn("IFS sign-in returned an unexpected response.");
        return null;
    }
    const answer = yield requestToken({ grant_type: "authorization_code", code: params.code, redirect_uri: result.redirectUri,
                                        client_id: clientId(), code_verifier: result.codeVerifier });
    if (!answer || !answer.token) {
        cooldownUntil = Date.now() + COOLDOWN_MS;
        return null;
    }
    cooldownUntil = 0;
    currentUser = null;
    return yield signedIn();
}

function* tokenLocked() {
    // Another caller may have signed in while this one waited.
    if (session && session.access_token && session.expires_at > now()) return session.access_token;
    trace("sso", "need a token: in-memory access token " + tokenInfo(session && session.access_token)
          + ", in-memory refresh token " + tokenInfo(session && session.refresh_token));
    if (!endpoints && !(yield discover())) return null;

    const saved = yield readCache();
    if (saved && saved.access_token && saved.expires_at > now()) {
        trace("sso", "using the saved access token");
        session = saved;
        return yield signedIn();
    }
    // The refresh token this session already holds, then the saved one.
    const candidates = [session && session.refresh_token, saved && saved.refresh_token]
        .filter((t, i, all) => t && all.indexOf(t) === i);
    trace("sso", candidates.length + " refresh token(s) to try");
    for (const candidate of candidates) {
        const answer = yield refresh(candidate);
        if (answer && answer.token) return yield signedIn();
        // IFS could not be asked: the session may still be alive, so no browser.
        if (!answer) return null;
    }
    session = null;
    return yield browserSignIn();
}

// A valid access token, signing in through the browser when the saved token
// and its refresh token no longer work. Null when IFS cannot be reached.
export function token() {
    if (!ifsUrl()) return Promise.resolve(null);
    if (session && session.access_token && session.expires_at > now()) return Promise.resolve(session.access_token);
    return exclusive(tokenLocked);
}

// ── keep-alive ──────────────────────────────────────────────────────────────

function* keepAliveLocked() {
    if (!ifsUrl()) return false;
    if (!endpoints && !(yield discover())) return false;
    const refreshToken = (session && session.refresh_token) || ((yield readCache()) || {}).refresh_token;
    if (!refreshToken) return false;
    const answer = yield refresh(refreshToken);
    if (answer && answer.token) return true;
    if (answer && answer.ended) {
        session = null;
        if (!endedReported) {
            endedReported = true;
            log.warn("The IFS sign-in has ended. The next IFS task opens the browser to sign in again.");
            ui.notify("Your IFS sign-in has ended. Project Notes asks you to sign in again the next time it needs IFS.",
                      { kind: "warning" });
        }
    }
    return false;
}

// Refreshes the sign-in even when the access token is still valid, so the SSO
// session does not idle out. Never opens the browser. False when there is no
// sign-in to keep, IFS cannot be reached, or the session has ended.
export function keepAlive() { return exclusive(keepAliveLocked); }

function startKeepAlive() {
    if (keepAliveTimer) return;
    trace("sso", "keep-alive every " + KEEP_ALIVE_MINUTES + " minutes");
    // A failure does not stop the timer: the next IFS task signs in again,
    // and the keep-alive goes on with the new session.
    keepAliveTimer = timers.every(KEEP_ALIVE_MINUTES, function* () {
        const alive = yield keepAlive();
        trace("sso", "keep-alive " + (alive ? "refreshed the sign-in" : "found no live sign-in"));
    });
}

export function stopKeepAlive() {
    if (keepAliveTimer) keepAliveTimer.cancel();
    keepAliveTimer = null;
}

// ── sign-out ────────────────────────────────────────────────────────────────

function* revoke(refreshToken) {
    if (!endpoints && !(yield discover())) return;
    if (!endpoints.revoke) {
        trace("sso", "the sign-in server has no revocation endpoint");
        return;
    }
    const response = yield http.fetch(endpoints.revoke, {
        method: "POST",
        headers: { "Content-Type": "application/x-www-form-urlencoded" },
        body: formEncode({ token: refreshToken, token_type_hint: "refresh_token", client_id: clientId() }),
        timeoutSeconds: 30,
    });
    trace("sso", "revocation answered " + response.status);
    if (!response.ok) log.warn("IFS did not revoke the sign-in (" + response.status + ").");
}

function* signOutLocked() {
    stopKeepAlive();
    let refreshToken = session && session.refresh_token;
    if (!refreshToken) {
        // Any saved sign-in, even one for other settings, goes.
        try { refreshToken = JSON.parse((yield secrets.get(TOKEN_ACCOUNT)) || "null").refresh_token; } catch (e) { refreshToken = null; }
    }
    yield clearCache();
    session = null;
    currentUser = null;
    cooldownUntil = 0;
    endedReported = false;
    if (!refreshToken) return false;
    // Revoked in the background: the sign-out is done once the token is gone here.
    run(revoke(refreshToken)).then(undefined, function (e) { log.warn("Revoking the IFS sign-in failed: " + e.message); });
    return true;
}

// Forgets the sign-in and asks IFS to revoke it. True when there was one.
export function signOut() { return exclusive(signOutLocked); }
