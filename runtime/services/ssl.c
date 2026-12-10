// ssl (ISslService): the game's TLS connections. TWEWY -Final Remix- has no online play: every request is refused
// (ResultAbort), as a console without network access would answer.
#include "../hle.h"
#include "../ipc.h"

#define SSL_R(desc) (123u | (uint32_t)(desc) << 9)
#define R_ABORT SSL_R(210)

static void ssl_service(Service *s, IpcReq *req, IpcResp *resp) {
    (void)s, (void)req;
    resp->result = R_ABORT;
}

SERVICE("ssl", ssl_u) { ssl_service(s, req, resp); }
SERVICE("ssl:s", ssl_s) { ssl_service(s, req, resp); }
