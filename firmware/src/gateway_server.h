#pragma once
#include <WebServer.h>

// WebServer otherwise replaces its single Digest nonce on every 401, invalidating
// other browsers and Home Assistant. Keep one time-limited challenge for all clients.
class GatewayServer : public WebServer {
public:
    GatewayServer() : WebServer(80) {}

    void prepareAuthentication() {
        if (!_snonce.isEmpty() && uint32_t(millis() - nonceAt_) < 3600000) return;
        _srealm = "Linklite";
        _snonce = _getRandomHexString();
        _sopaque = _getRandomHexString();
        nonceAt_ = millis();
    }

    void challenge() {
        String auth = header("Authorization");
        bool stale = auth.startsWith("Digest ") &&
                     _extractParam(auth, "nonce=\"", '"') != _snonce;
        String challenge = "Digest realm=\"" + _srealm + "\", qop=\"auth\", nonce=\"" +
                           _snonce + "\", opaque=\"" + _sopaque + "\"";
        if (stale) challenge += ", stale=true";
        sendHeader("WWW-Authenticate", challenge);
        sendHeader("Cache-Control", "no-store");
        send(401, "application/json", "{\"error\":\"Authentication required\"}");
    }

    void invalidateAuthentication() { _snonce = ""; }

private:
    uint32_t nonceAt_ = 0;
};
