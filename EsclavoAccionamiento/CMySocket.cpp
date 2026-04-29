#include "pch.h"
#include "CMySocket.h"
#include "EsclavoACcionamientoDlg.h"
#include "ModBusSlave.h"

// ── Helper: receive exactly 'needed' bytes, looping until complete ──────────
static bool RecvAll(CSocket& sock, unsigned char* buf, int needed)
{
    int received = 0;
    while (received < needed)
    {
        int n = sock.Receive(buf + received, needed - received);
        if (n <= 0) return false;   // error or graceful close
        received += n;
    }
    return true;
}

// ── Worker thread: runs the receive loop off the UI thread ──────────────────
struct ClientContext {
    SOCKET      rawSocket;
    CEsclavoACcionamientoDlg* pDlg;
};

static UINT ClientThreadProc(LPVOID pParam)
{
    ClientContext* ctx = (ClientContext*)pParam;
    CEsclavoACcionamientoDlg* pDlg = ctx->pDlg;

    // Wrap the raw SOCKET in a CSocket so we can call Receive/Send
    CSocket client;
    client.Attach(ctx->rawSocket);
    delete ctx;

    unsigned char header[7];
    unsigned char pdu[260];
    unsigned char response[300];

    pDlg->SetDlgItemText(IDC_MSG, "Cliente conectado");

    while (true)
    {
        // 1. Read the fixed 7-byte MBAP header first
        if (!RecvAll(client, header, 7)) break;

        // 2. The 'length' field tells us how many more bytes follow
        unsigned short remaining = ntohs(*(unsigned short*)&header[4]);
        if (remaining == 0 || remaining > 260) break;   // sanity check

        // 3. Read exactly those bytes (Unit ID already in header[6], but
        //    the master re-sends it as the first byte of 'remaining')
        if (!RecvAll(client, pdu, (int)remaining)) break;

        // 4. Reassemble into one contiguous buffer for BuildResponse
        unsigned char fullFrame[300];
        memcpy(fullFrame,     header, 7);
        memcpy(fullFrame + 7, pdu,    remaining);
        int fullLen = 7 + (int)remaining;

        // 5. Build and send the response
        int resLen = CModbusSlave::BuildResponse(
            fullFrame, fullLen, response,
            (pDlg->m_fren != 0),
            (pDlg->m_izq  != 0),
            (pDlg->m_der  != 0),
            1,   // Slave ID
            0    // regBase = 0  (Modbus Doctor sends 0x0000 for register 400001)
        );

        if (resLen > 0)
            client.Send(response, resLen);
    }

    client.Detach();   // we'll close via the raw handle below
    closesocket(ctx ? ctx->rawSocket : INVALID_SOCKET);
    pDlg->SetDlgItemText(IDC_MSG, "Conex. Terminada");
    return 0;
}

// ── OnAccept: accept and hand off immediately ────────────────────────────────
void CMySocket::OnAccept(int err)
{
    if (err != 0) return;

    // Accept gives us a temporary CSocket — extract the raw handle
    CSocket tempClient;
    if (!Accept(tempClient))
    {
        pDlg->SetDlgItemText(IDC_MSG, "Accept() failed");
        return;
    }

    // Pass ownership to the worker thread via a raw SOCKET
    ClientContext* ctx = new ClientContext();
    ctx->rawSocket = tempClient.Detach();  // detach so ~CSocket() doesn't close it
    ctx->pDlg      = pDlg;

    AfxBeginThread(ClientThreadProc, ctx);
}