#include "clip_web.h"

#include "clip_history.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

namespace {

std::atomic<bool> g_running{false};
std::atomic<int> g_listen_fd{-1};
std::thread g_thread;
uint16_t g_port = 80;

// 网页是编译进程序的常量,不占运行时内存;条目内容直接从历史缓冲发送。
const char PAGE[] = R"raw(<!DOCTYPE html>
<html lang="zh"><head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<meta name="color-scheme" content="light dark">
<title>网络剪贴板 · pjournal</title>
<style>
:root{
  --bg:#f4f6fa;--panel:#fff;--panel-2:#fafbfe;--text:#1b1f27;--muted:#6b7280;
  --line:#e3e7ef;--line-2:#d5dbe6;--accent:#3b6ef5;--accent-2:#7c5cff;
  --danger:#d92d20;--ok-bg:#e9f9f1;--ok-ink:#0a6b45;--err-bg:#fdecea;--err-ink:#a4241b;
  --hover:#f2f5fd;--sel:#eaf0ff;
  --shadow:0 1px 2px rgba(16,24,40,.06),0 8px 24px rgba(16,24,40,.06);
}
@media(prefers-color-scheme:dark){
  :root{
    --bg:#0e1116;--panel:#161a21;--panel-2:#12161c;--text:#e7eaf0;--muted:#98a2b3;
    --line:#252b35;--line-2:#313846;--accent:#6b95ff;--accent-2:#9b7cff;
    --danger:#ff6b6b;--ok-bg:#0f2a21;--ok-ink:#7be2b4;--err-bg:#2b1517;--err-ink:#ff9aa1;
    --hover:#1a2029;--sel:#1b2742;
    --shadow:0 1px 2px rgba(0,0,0,.5),0 8px 24px rgba(0,0,0,.35);
  }
}
*{box-sizing:border-box}
body{
  margin:0;
  background:radial-gradient(1100px 380px at 50% -170px,rgba(59,110,245,.14),transparent 70%),var(--bg);
  color:var(--text);
  font:15px/1.55 system-ui,-apple-system,"Segoe UI",Roboto,"Helvetica Neue","PingFang SC","Noto Sans CJK SC","Microsoft YaHei",sans-serif;
  -webkit-font-smoothing:antialiased;
}
.wrap{max-width:980px;margin:0 auto;padding:28px 18px 56px}
header{display:flex;align-items:center;gap:14px;margin-bottom:22px}
.logo{flex:0 0 auto;width:44px;height:44px;border-radius:14px;display:grid;place-items:center;color:#fff;
  background:linear-gradient(135deg,var(--accent),var(--accent-2));box-shadow:var(--shadow)}
.logo svg{width:22px;height:22px}
.title h1{margin:0;font-size:19px;font-weight:650;letter-spacing:.2px}
.title .sub{margin-top:2px;color:var(--muted);font-size:12.5px}
.pill{margin-left:auto;flex:0 0 auto;color:var(--muted);font-size:12.5px;padding:6px 12px;border-radius:999px;
  background:var(--panel);border:1px solid var(--line);box-shadow:var(--shadow);font-variant-numeric:tabular-nums}
.card{background:var(--panel);border:1px solid var(--line);border-radius:16px;box-shadow:var(--shadow);overflow:hidden}
.card+.card{margin-top:16px}
.card-h{display:flex;align-items:center;gap:10px;padding:13px 16px;border-bottom:1px solid var(--line);
  font-size:13.5px;font-weight:600}
.card-h .hint{margin-left:auto;font-weight:400;color:var(--muted);font-size:12px}
.tbl{width:100%;border-collapse:collapse;table-layout:fixed}
th,td{padding:10px 14px;text-align:left;border-bottom:1px solid var(--line);font-size:13.5px;vertical-align:middle}
th{font-size:12px;font-weight:600;color:var(--muted);background:var(--panel-2);letter-spacing:.3px}
.c-i{width:58px;color:var(--muted);font-variant-numeric:tabular-nums}
.c-b{width:92px;color:var(--muted);font-variant-numeric:tabular-nums;white-space:nowrap}
.c-a{width:172px;text-align:right}
tbody tr{transition:background .12s}
tbody tr:hover{background:var(--hover)}
tbody tr.sel{background:var(--sel)}
tbody tr:last-child td{border-bottom:none}
.pv{cursor:pointer;font-family:ui-monospace,SFMono-Regular,Menlo,Consolas,"Liberation Mono",monospace;
  font-size:12.5px;white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.pv:hover{color:var(--accent)}
.empty{padding:34px 14px;text-align:center;color:var(--muted)}
.btn{appearance:none;border:1px solid var(--line-2);background:var(--panel);color:var(--text);
  padding:7px 14px;border-radius:10px;font:inherit;font-size:13px;cursor:pointer;
  transition:background .12s,border-color .12s,transform .06s}
.btn:hover{background:var(--hover)}
.btn:active{transform:translateY(1px)}
.btn:focus-visible{outline:2px solid var(--accent);outline-offset:2px}
.btn.sm{padding:4px 10px;border-radius:8px;font-size:12px}
.btn.primary{background:var(--accent);border-color:var(--accent);color:#fff}
.btn.primary:hover{filter:brightness(1.07);background:var(--accent)}
.btn.danger{color:var(--danger);border-color:rgba(217,45,32,.35)}
.btn.danger:hover{background:var(--err-bg)}
.editor{padding:14px 16px 16px}
textarea{width:100%;min-height:230px;resize:vertical;padding:14px;border-radius:12px;
  border:1px solid var(--line-2);background:var(--panel-2);color:var(--text);
  font:13px/1.55 ui-monospace,SFMono-Regular,Menlo,Consolas,"Liberation Mono",monospace;outline:none}
textarea:focus{border-color:var(--accent);box-shadow:0 0 0 3px rgba(59,110,245,.22)}
.toolbar{display:flex;gap:8px;flex-wrap:wrap;margin-top:12px;align-items:center}
.toolbar .grow{flex:1}
.note{color:var(--muted);font-size:12px}
kbd{font:11px ui-monospace,monospace;border:1px solid var(--line-2);border-bottom-width:2px;
  border-radius:5px;padding:1px 5px;background:var(--panel-2)}
#toast{position:fixed;left:50%;top:18px;z-index:20;transform:translate(-50%,-14px);opacity:0;pointer-events:none;
  padding:9px 16px;border-radius:11px;font-size:13px;box-shadow:var(--shadow);transition:opacity .2s,transform .2s}
#toast.show{opacity:1;transform:translate(-50%,0)}
#toast.ok{background:var(--ok-bg);color:var(--ok-ink)}
#toast.err{background:var(--err-bg);color:var(--err-ink)}
@media(max-width:620px){
  .wrap{padding:20px 12px 40px}
  .c-i,.c-b{display:none}
  .c-a{width:132px}
  th,td{padding:10px}
  .btn.sm{padding:4px 8px}
}
</style></head><body>
<div class="wrap">
<header>
  <div class="logo"><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><rect x="9" y="9" width="13" height="13" rx="2"/><path d="M5 15H4a2 2 0 0 1-2-2V4a2 2 0 0 1 2-2h9a2 2 0 0 1 2 2v1"/></svg></div>
  <div class="title"><h1>网络剪贴板</h1><div class="sub">pjournal · 在电脑上查看和编辑设备剪贴板历史</div></div>
  <div class="pill" id="count">0 条</div>
</header>
<div id="toast" role="status" aria-live="polite"></div>
<section class="card">
  <div class="card-h">历史记录<span class="hint">最新的在最前 · 点击内容载入编辑</span></div>
  <table class="tbl">
    <thead><tr><th class="c-i">#</th><th>内容（首行）</th><th class="c-b">大小</th><th class="c-a">操作</th></tr></thead>
    <tbody id="list"></tbody>
  </table>
</section>
<section class="card">
  <div class="card-h">编辑区<span class="hint">保存后即写入设备剪贴板历史</span></div>
  <div class="editor">
    <textarea id="txt" placeholder="在 PC 上粘贴文本，点“保存”即写入设备剪贴板历史（最新的在最前）"></textarea>
    <div class="toolbar">
      <button class="btn" onclick="newEntry()">新建</button>
      <button class="btn primary" onclick="save()">保存</button>
      <button class="btn danger" onclick="del()">删除当前条目</button>
      <span class="grow"></span>
      <span class="note"><kbd>Ctrl</kbd>+<kbd>S</kbd> 保存</span>
    </div>
  </div>
</section>
</div>
<script>
var cur=-1,toastTimer=0;
function $(id){return document.getElementById(id)}
function esc(s){return s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/"/g,'&quot;')}
function fmt(n){if(n<1024)return n+' B';if(n<1048576)return (n/1024).toFixed(n<10240?1:0)+' KB';return (n/1048576).toFixed(1)+' MB'}
function msg(t,ok){var e=$('toast');e.textContent=t;e.className=(ok?'ok':'err')+' show';clearTimeout(toastTimer);toastTimer=setTimeout(function(){e.className=ok?'ok':'err'},2400)}
function load(){
 fetch('/api/list').then(r=>r.json()).then(d=>{
  $('count').textContent=d.length+' 条';
  var h='';
  d.forEach(e=>{h+='<tr class="'+(e.i===cur?'sel':'')+'"><td class="c-i">'+e.i+'</td><td class="pv" title="点击载入" onclick="edit('+e.i+')">'+esc(e.preview||'（空）')+'</td><td class="c-b">'+fmt(e.len)+'</td><td class="c-a"><button class="btn sm" onclick="edit('+e.i+')">编辑</button> <button class="btn sm danger" onclick="delAt('+e.i+')">删除</button></td></tr>'});
  if(!d.length)h='<tr><td colspan="4" class="empty">暂无条目，在上方新建或粘贴文本</td></tr>';
  $('list').innerHTML=h;
 }).catch(()=>msg('加载失败',false));
}
function edit(i){fetch('/api/item?i='+i).then(r=>r.text()).then(t=>{cur=i;$('txt').value=t;load();msg('已载入第 '+i+' 条',true)}).catch(()=>msg('读取失败',false))}
function newEntry(){cur=-1;$('txt').value='';load();$('txt').focus();msg('输入新文本后点保存',true)}
function save(){
 var body=$('txt').value;
 if(!body){msg('内容为空',false);return}
 var url=cur<0?'/api/add':'/api/item?i='+cur;
 fetch(url,{method:'POST',headers:{'Content-Type':'text/plain; charset=utf-8'},body:body})
 .then(r=>r.json()).then(d=>{if(d.ok){msg('已保存',true);load()}else msg('保存失败：'+(d.error||''),false)})
 .catch(()=>msg('保存失败',false));
}
function del(){if(cur>=0)delAt(cur);else msg('先选择一条',false)}
function delAt(i){if(!confirm('删除第 '+i+' 条？'))return;fetch('/api/delete?i='+i,{method:'POST'}).then(r=>r.json()).then(d=>{
 if(d.ok){if(cur===i)cur=-1;else if(cur>i)cur--;if(cur<0)$('txt').value='';}
 msg(d.ok?'已删除':('删除失败：'+(d.error||'')),d.ok);load()})}
document.addEventListener('keydown',function(e){if((e.ctrlKey||e.metaKey)&&e.key.toLowerCase()==='s'){e.preventDefault();save()}});
load();
</script></body></html>)raw";

bool send_all(int fd, const void *data, size_t len) {
    const char *p = (const char *)data;
    while(len > 0) {
        ssize_t n = send(fd, p, len, MSG_NOSIGNAL);
        if(n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

void send_response(int fd, int code, const char *status, const char *ctype,
                   const std::string &body) {
    char hdr[256];
    int n = snprintf(hdr, sizeof(hdr),
                     "HTTP/1.1 %d %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %u\r\n"
                     "Cache-Control: no-store\r\n"
                     "Connection: close\r\n\r\n",
                     code, status, ctype, (unsigned)body.size());
    if(n <= 0) return;
    if(!send_all(fd, hdr, (size_t)n)) return;
    send_all(fd, body.data(), body.size());
}

void send_json(int fd, const std::string &json) {
    send_response(fd, 200, "OK", "application/json; charset=utf-8", json);
}

void send_ok(int fd) { send_json(fd, "{\"ok\":true}"); }

void send_error(int fd, const char *msg) {
    std::string out = "{\"ok\":false,\"error\":\"";
    out += msg;
    out += "\"}";
    send_json(fd, out);
}

struct Request {
    std::string method;
    std::string path;
    std::string query;
    std::string body;
};

bool read_request(int fd, Request &req) {
    std::string buf;
    char tmp[2048];
    size_t header_end = std::string::npos;
    while((header_end = buf.find("\r\n\r\n")) == std::string::npos) {
        if(buf.size() > 16384) return false;
        ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if(n <= 0) return false;
        buf.append(tmp, (size_t)n);
    }

    const std::string header = buf.substr(0, header_end);
    const std::string rest = buf.substr(header_end + 4);
    size_t line_end = header.find("\r\n");
    std::string first = header.substr(0, line_end == std::string::npos ? header.size() : line_end);
    size_t sp1 = first.find(' ');
    size_t sp2 = sp1 == std::string::npos ? std::string::npos : first.find(' ', sp1 + 1);
    if(sp1 == std::string::npos || sp2 == std::string::npos) return false;
    req.method = first.substr(0, sp1);
    std::string target = first.substr(sp1 + 1, sp2 - sp1 - 1);
    size_t qpos = target.find('?');
    req.path = target.substr(0, qpos);
    req.query = qpos == std::string::npos ? "" : target.substr(qpos + 1);

    size_t content_len = 0;
    size_t pos = line_end == std::string::npos ? header.size() : line_end + 2;
    while(pos < header.size()) {
        size_t e = header.find("\r\n", pos);
        std::string line = header.substr(pos, e == std::string::npos ? std::string::npos : e - pos);
        size_t colon = line.find(':');
        if(colon != std::string::npos) {
            std::string key = line.substr(0, colon);
            for(char &c : key) c = (char)tolower((unsigned char)c);
            if(key == "content-length") content_len = (size_t)strtoul(line.c_str() + colon + 1, nullptr, 10);
        }
        if(e == std::string::npos) break;
        pos = e + 2;
    }
    if(content_len > CLIPHIST_MAX_BYTES) return false;

    req.body = rest;
    while(req.body.size() < content_len) {
        ssize_t n = recv(fd, tmp, sizeof(tmp), 0);
        if(n <= 0) return false;
        req.body.append(tmp, (size_t)n);
    }
    if(req.body.size() > content_len) req.body.resize(content_len);
    return true;
}

bool query_index(const std::string &query, int &out) {
    size_t pos = query.find("i=");
    if(pos == std::string::npos) return false;
    pos += 2;
    size_t end = query.find('&', pos);
    std::string v = query.substr(pos, end == std::string::npos ? std::string::npos : end - pos);
    if(v.empty()) return false;
    char *stop = nullptr;
    long n = strtol(v.c_str(), &stop, 10);
    if(stop == v.c_str() || *stop != '\0') return false;
    if(n < 0 || n >= CLIPHIST_MAX_ENTRIES) return false;
    out = (int)n;
    return true;
}

// 首行预览(最多 64 字节,UTF-8 边界),按 JSON 字符串转义。
std::string json_preview(const char *p, uint32_t len) {
    std::string out;
    size_t k = 0;
    while(k < len && k < 64) {
        unsigned char c = (unsigned char)p[k];
        if(c == '\n' || c == '\r') break;
        size_t step = 1;
        if((c & 0xE0) == 0xC0) step = 2;
        else if((c & 0xF0) == 0xE0) step = 3;
        else if((c & 0xF8) == 0xF0) step = 4;
        if(k + step > len || k + step > 64) break;
        if(c == '"' || c == '\\') {
            out += '\\';
            out += (char)c;
        } else if(c < 0x20) {
            out += ' ';
        } else {
            out.append(p + k, step);
        }
        k += step;
    }
    return out;
}

void handle_list(int fd) {
    const int n = cliphist_count();
    std::string out = "[";
    for(int i = 0; i < n; ++i) {
        std::string data;
        bool linewise = false;
        if(!cliphist_get(i, data, &linewise)) continue;  // 期间被删掉了
        if(out.size() > 1) out += ',';
        out += "{\"i\":" + std::to_string(i);
        out += ",\"len\":" + std::to_string((uint32_t)data.size());
        out += ",\"linewise\":";
        out += linewise ? "1" : "0";
        out += ",\"preview\":\"" + json_preview(data.data(), (uint32_t)data.size()) + "\"}";
    }
    out += "]";
    send_json(fd, out);
}

void handle_item_get(int fd, const Request &req) {
    int i = 0;
    if(!query_index(req.query, i)) {
        send_error(fd, "bad index");
        return;
    }
    std::string data;
    if(!cliphist_get(i, data)) {
        send_response(fd, 404, "Not Found", "text/plain; charset=utf-8", "not found");
        return;
    }
    send_response(fd, 200, "OK", "text/plain; charset=utf-8", data);
}

void handle_item_post(int fd, const Request &req) {
    int i = 0;
    if(!query_index(req.query, i)) {
        send_error(fd, "bad index");
        return;
    }
    if(req.body.empty()) {
        send_error(fd, "body empty/too large");
        return;
    }
    if(cliphist_replace_raw(i, req.body.data(), req.body.size())) send_ok(fd);
    else send_error(fd, "replace failed");
}

void handle_add(int fd, const Request &req) {
    if(req.body.empty()) {
        send_error(fd, "body empty/too large");
        return;
    }
    // PC 传来的文本按普通文本处理(不用 vi 的整行语义)。
    if(cliphist_add_raw(req.body.data(), req.body.size(), false)) send_ok(fd);
    else send_error(fd, "add failed");
}

void handle_delete(int fd, const Request &req) {
    int i = 0;
    if(!query_index(req.query, i)) {
        send_error(fd, "bad index");
        return;
    }
    // 浏览器可能拿着过期的索引(比如另开标签页删过),越界要明确报错。
    if(i >= cliphist_count()) {
        send_error(fd, "index out of range");
        return;
    }
    cliphist_remove(i);
    send_ok(fd);
}

void serve_connection(int fd) {
    Request req;
    if(!read_request(fd, req)) {
        send_error(fd, "bad request");
        return;
    }
    if(req.path == "/" || req.path == "/index.html") {
        send_response(fd, 200, "OK", "text/html; charset=utf-8", std::string(PAGE));
    } else if(req.path == "/api/list" && req.method == "GET") {
        handle_list(fd);
    } else if(req.path == "/api/item" && req.method == "GET") {
        handle_item_get(fd, req);
    } else if(req.path == "/api/item" && req.method == "POST") {
        handle_item_post(fd, req);
    } else if(req.path == "/api/add" && req.method == "POST") {
        handle_add(fd, req);
    } else if(req.path == "/api/delete" && req.method == "POST") {
        handle_delete(fd, req);
    } else {
        send_response(fd, 404, "Not Found", "text/plain; charset=utf-8", "not found");
    }
}

// 一次只处理一条连接:浏览器并发请求会排在 backlog 里依次处理。
// 历史表因此天然串行,不需要额外加锁。
void accept_loop() {
    while(g_running.load()) {
        int listen_fd = g_listen_fd.load();
        if(listen_fd < 0) break;
        int fd = accept(listen_fd, nullptr, nullptr);
        if(fd < 0) {
            if(!g_running.load()) break;
            usleep(20000);
            continue;
        }
        struct timeval tv {};
        tv.tv_sec = 2;
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        serve_connection(fd);
        shutdown(fd, SHUT_WR);
        close(fd);
    }
}

}  // namespace

bool clip_web_active() { return g_running.load(); }
uint16_t clip_web_port() { return g_port; }

bool clip_web_start(uint16_t port) {
    if(g_running.load()) return true;

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) return false;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    sockaddr_in addr {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if(bind(fd, (sockaddr *)&addr, sizeof(addr)) != 0 || listen(fd, 8) != 0) {
        close(fd);
        return false;
    }
    signal(SIGPIPE, SIG_IGN);

    g_port = port;
    g_listen_fd.store(fd);
    g_running.store(true);
    try {
        g_thread = std::thread(accept_loop);
    } catch(...) {
        g_running.store(false);
        g_listen_fd.store(-1);
        close(fd);
        return false;
    }
    return true;
}

void clip_web_stop() {
    if(!g_running.exchange(false)) return;
    int fd = g_listen_fd.exchange(-1);
    if(fd >= 0) {
        shutdown(fd, SHUT_RDWR);
        close(fd);
    }
    if(g_thread.joinable()) g_thread.join();
}
