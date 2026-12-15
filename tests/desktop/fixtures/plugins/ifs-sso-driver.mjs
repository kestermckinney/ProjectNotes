// Drives the IFS Cloud plugin's sso.mjs (copied next to this file) for
// tst_pluginhost: one scenario per menu id, reported as
// {menuId, ok, result | error} through ui.message.
import { ui } from "projectnotes";
import { keepAlive, keepAliveRunning, reset, signOut, token, user } from "./sso.mjs";

function report(menuId, ok, value) {
    return ui.message(JSON.stringify(ok ? { menuId, ok, result: value }
                                        : { menuId, ok, error: { code: value.code || null, message: value.message } }));
}

const scenarios = {
    *token() { return { token: yield token(), user: user(), keepAlive: keepAliveRunning() }; },
    *keepAlive() { return yield keepAlive(); },
    // Three callers at once, the way the background sync, the keep-alive and
    // a menu can meet. The lock runs their refreshes one after another.
    *concurrent() {
        reset();   // drop the in-memory access token so each caller must refresh or wait
        const results = yield [token(), keepAlive(), token()];
        return { first: results[0], alive: results[1], third: results[2] };
    },
    *signOut() { return { signedOut: yield signOut(), keepAlive: keepAliveRunning() }; },
    *reset() { reset(); return true; },
};

export function* onMenu(menuId) {
    try {
        yield report(menuId, true, yield scenarios[menuId]());
    } catch (e) {
        yield report(menuId, false, e);
    }
}
