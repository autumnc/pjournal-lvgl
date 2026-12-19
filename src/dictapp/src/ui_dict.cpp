#include "ui_dict.h"

#include "app.h"
#include "dict/dict_font_set.h"
#include "dict/dict_session.h"
#include "ui.h"
#include "util.h"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace dictapp {

namespace ui_dict {

namespace {

struct Job {
    enum class Kind { Open, Lookup, Relayout };
    Kind kind = Kind::Open;
    dict::Dictionary dict;  // Open 用
    std::string key;        // Lookup 用
    int width = 0;          // Open / Relayout 用
    int height = 0;
    int font_px = 0;
};

std::mutex g_job_mutex;
std::condition_variable g_job_cv;
std::deque<Job> g_jobs;
bool g_worker_running = false;
std::thread g_worker;

// —— 以下全是主线程的东西 ——
//
// 工作线程只通过 app_post 投闭包回来改它们,所以读的时候不用加锁,忙不忙也就不会
// 出现「读到一半」的问题。
//
// outstanding 是「喊出去还没回音的活」:入队 +1,工作线程干完投回来的闭包里 -1。
// open() 会把排队的活丢掉,那些不会再有人回音,所以当场的那个减法不能忘。
int g_outstanding = 0;
std::string g_stage;
std::string g_error;
// 索引好了(搜索屏能用)/ 内嵌字体也装好了(词条屏能画)。两个分开,是因为装载
// 拆成了两段,而中间那十几秒正是「搜索屏先用起来」的全部意义。详见 ui_dict.h。
bool g_ready = false;
bool g_fonts_ready = false;
bool g_found = true;
std::string g_pending_key;
// 「读不出来」的原因(LZO 正文、加密、@@@LINK 成环…)。空 = 就是没这个词。
std::string g_lookup_error;
int g_font_px = 24;

// 会话本体进程活多久它就活多久。**故意不析构** —— 退出时字体装载可能还在几十 MB
// 的 mdd 里刨,在析构里等它不如让内核一键回收。换词典复用同一个对象(Session::open
// 自己会先 close())。
dict::Session &session_impl() {
    static dict::Session *s = new dict::Session();
    return *s;
}

// 系统字体目录。设备上其实只有 ~/.fonts 一处(挂在 eMMC 的一个小分区上);后面那
// 几个是主机上跑同一个界面时才有。list_font_files 打不开的目录直接跳过,列在这儿
// 没有代价。
struct FontPaths {
    std::string fallback;
    std::string extension;
};

// 只在工作线程上算,而且只算一次:逐支开 face 验汉字要过一遍目录里所有字体,
// 每次换词典重来一遍不值当。
const FontPaths &font_paths() {
    static const FontPaths paths = [] {
        FontPaths p;
        const dict::SystemFonts found = dict::find_system_fonts(font_dirs());
        p.fallback = found.fallback;
        p.extension = found.extension;
        return p;
    }();
    return paths;
}

// 一个活炸了的时候,把「忙」这一步该投的账投回去 —— 不投的话界面会永远停在加载
// 态上。装载失败和查词失败该说的话不一样,所以分开写。
void report_job_failure(const Job &job, const std::string &what) {
    if(job.kind == Job::Kind::Open) {
        app_post([what] {
            g_ready = false;
            g_error = "装载这部词典时出错:" + what;
            g_stage.clear();
        });
    } else if(job.kind == Job::Kind::Lookup) {
        app_post([what] {
            g_found = false;
            g_lookup_error = "查这个词时出错:" + what;
        });
    }
}

// 工作线程上跑的活。整段包在 try 里:mdict-cpp 和 litehtml 都会 throw,漏出这个
// 线程就是 std::terminate —— 400MB 的机器上光是 bad_alloc 就不能不防。
void handle(const Job &job) {
    dict::Session &s = session_impl();
    try {
        switch(job.kind) {
        case Job::Kind::Open: {
            const auto progress = [](const std::string &stage) {
                app_post([stage] {
                    g_stage = stage;
                    app_invalidate();
                });
            };
            // 上半段:索引。几秒钟,完了搜索屏就能开工。
            const bool ok = s.open_index(job.dict, job.width, job.height, job.font_px,
                                        progress);
            app_post([ok] {
                g_ready = ok;
                g_error = ok ? std::string() : session_impl().error();
                if(ok) g_stage.clear();
            });
            if(!ok) break;

            // 下半段:内嵌字体。这一段才是十几秒的那一段,而搜索屏在这期间已经能
            // 打字、看候选了 —— 拆两段就是为了这里。系统字体的挑选推到索引就绪
            // 之后再做,别让它挡在搜索屏前面。
            //
            // 失败不往上抛:装不上字体链里还有兜底字体,正文照样看,只是样式和内嵌
            // 字体没了 —— 为这个把整部词典判成「打不开」不值当。但得说一声:不说的话
            // 用户只看到「怎么字这么丑」,查不出原因。(ui_notice 自己就是投给主线程的。)
            const FontPaths &paths = font_paths();
            try {
                s.load_fonts(paths.fallback, paths.extension, progress);
            } catch(std::exception &ex) {
                const std::string what = ex.what();
                ui_notice("内嵌字体装不上(" + what + "),改用兜底字体");
            } catch(...) {
                ui_notice("内嵌字体装不上,改用兜底字体");
            }
            app_post([] { g_fonts_ready = true; });
            break;
        }
        case Job::Kind::Lookup: {
            const std::string key = job.key;
            const bool found = s.lookup(key);
            app_post([found, key] {
                // 查不到不是「错」,是这一部词典里没有这个词。名字留着(界面上「正在查
                // 「××」」那一刻要用),换成 lookup_found() 告诉界面该怎么提示。
                g_found = found;
                if(found) g_pending_key = key;
                // 读不出来(LZO/加密/成环)才是错 —— 把原因带上,界面照念。
                g_lookup_error = found ? std::string() : session_impl().lookup_error();
                g_error.clear();
            });
            break;
        }
        case Job::Kind::Relayout:
            s.relayout(job.width, job.height, job.font_px);
            break;
        }
    } catch(std::exception &ex) {
        report_job_failure(job, ex.what());
    } catch(...) {
        report_job_failure(job, "未知错误");
    }
}

void worker_main() {
    for(;;) {
        Job job;
        {
            std::unique_lock<std::mutex> lock(g_job_mutex);
            g_job_cv.wait(lock, [] { return !g_jobs.empty() || !g_worker_running; });
            if(!g_worker_running && g_jobs.empty()) return;
            job = std::move(g_jobs.front());
            g_jobs.pop_front();
        }
        handle(job);
        // 一个活干完才把「忙」往下减。减到零之前界面一直画加载态。
        app_post([] {
            if(g_outstanding > 0) --g_outstanding;
        });
    }
}

void ensure_worker() {
    if(g_worker.joinable()) return;
    {
        std::lock_guard<std::mutex> lock(g_job_mutex);
        g_worker_running = true;
    }
    g_worker = std::thread(worker_main);
}

void enqueue(Job job) {
    ensure_worker();
    {
        std::lock_guard<std::mutex> lock(g_job_mutex);
        g_jobs.push_back(std::move(job));
    }
    ++g_outstanding;
    g_job_cv.notify_one();
}

}  // namespace

void open(const dict::Dictionary &d, int width, int height, int font_px) {
    if(!d.ok()) {
        g_error = "这不是一个词典目录:" + d.dir;
        app_invalidate();
        return;
    }
    g_error.clear();
    g_ready = false;
    g_fonts_ready = false;
    g_pending_key.clear();
    // 换词典等于把「上次查到没有」这笔账作废 —— 新词典还没人问过。
    g_found = true;
    g_lookup_error.clear();
    g_font_px = font_px;
    g_stage = "打开索引";
    {
        std::lock_guard<std::mutex> lock(g_job_mutex);
        // 还没轮到跑的活算的是上一部词典的事,跑完只会把界面拉回去,丢掉。已经跑
        // 起来那个拦不住 —— 它投回来的闭包会先到,被下面这次 open 的闭包盖掉。
        g_outstanding -= (int)g_jobs.size();
        if(g_outstanding < 0) g_outstanding = 0;
        g_jobs.clear();
    }
    Job job;
    job.kind = Job::Kind::Open;
    job.dict = d;
    job.width = width;
    job.height = height;
    job.font_px = font_px;
    enqueue(std::move(job));
    app_invalidate();
}

void lookup(const std::string &key) {
    if(key.empty()) return;
    Job job;
    job.kind = Job::Kind::Lookup;
    job.key = key;
    g_pending_key = key;
    // 问出去的那一刻先当「查得到」:结果回来之前界面上是加载态,不该先闪一下
    // 「没有这个词」。
    g_found = true;
    g_lookup_error.clear();
    enqueue(std::move(job));
    app_invalidate();
}

void relayout(int width, int height, int font_px) {
    if(!g_ready) return;
    g_font_px = font_px;
    ensure_worker();
    bool merged = false;
    {
        std::lock_guard<std::mutex> lock(g_job_mutex);
        // 连续按「+/-」时队列里往往积了好几个 Relayout。它们都只是「按最新字号重建
        // 一遍文档」,后一个覆盖前一个即可 —— 合并成最后一个,不重复 +outstanding。
        if(!g_jobs.empty() && g_jobs.back().kind == Job::Kind::Relayout) {
            Job &pending = g_jobs.back();
            pending.width = width;
            pending.height = height;
            pending.font_px = font_px;
            merged = true;
        }
    }
    if(merged) {
        g_job_cv.notify_one();
        app_invalidate();
        return;
    }
    Job job;
    job.kind = Job::Kind::Relayout;
    job.width = width;
    job.height = height;
    job.font_px = font_px;
    enqueue(std::move(job));
    app_invalidate();
}

void shutdown() {
    {
        std::lock_guard<std::mutex> lock(g_job_mutex);
        g_jobs.clear();
        g_worker_running = false;
    }
    g_job_cv.notify_all();
    // 不 join:工作线程可能正卡在字体装载里,退出路径上等它十几秒没有意义。
    // 进程一退,内核把它的地址空间整个收掉,比在这里同步干净得多。
    if(g_worker.joinable()) g_worker.detach();
}

bool busy() { return g_outstanding > 0; }
const std::string &stage() { return g_stage; }
const std::string &error() { return g_error; }
bool ready() { return g_ready; }
bool fonts_ready() { return g_fonts_ready; }

dict::Session *session() { return g_ready ? &session_impl() : nullptr; }

const std::string &pending_key() { return g_pending_key; }

bool lookup_found() { return g_found; }

const std::string &lookup_error() { return g_lookup_error; }

int font_px() { return g_font_px; }

std::vector<std::string> font_dirs() {
    return {
        home_dir() + "/.fonts",
        "/usr/share/fonts/noto-cjk",
        "/usr/share/fonts/opentype/noto",
        "/usr/share/fonts/truetype/noto",
        "/usr/share/fonts/truetype/dejavu",
        "/usr/share/fonts/TTF",
        "/usr/share/fonts/OTF",
    };
}

}  // namespace ui_dict

}  // namespace dictapp
