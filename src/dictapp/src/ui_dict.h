#pragma once

#include <string>
#include <vector>

#include "dict/dictionary.h"

namespace dictapp {

namespace dict {
class Session;
}

// 当前打开的词典 —— 界面这一侧的宿主。真正干活的是 dict::Session(排版、字体、
// 图片缓存都在它里面),这里只多两件事:
//
//   1. 一个工作线程。装载内嵌字体是秒级(万象指掌 39MB 要十几秒),查词也要一秒
//      上下,都不该在主线程上做;界面层是「请求 → 显示加载态 → 结果到了再画」。
//   2. 一份主线程侧的镜像(现在在忙什么、打开完没有、报什么错)。镜像由工作线程
//      通过 app_post 投闭包回来改,所以读它永远是主线程的事,不用加锁。
//
// **装载分两段**(见 dict_session.h):索引几秒就绪,内嵌字体要十几秒。所以这里有
// 两个「好了」的标志 —— ready() 是索引好了,fonts_ready() 是字体也好了。中间那一段
// 搜索屏必须能用(打字、看候选),这是拆两段的全部理由。
//
// **忙碌约定**:busy() 为真时,Session 里跟「词条」有关的那部分(字体链、文档、
// 容器)可能正被工作线程改,所以 draw / relayout / lookup 一律不能碰 —— session()
// 就算给得出指针也不能用。唯一让路的是「索引好了、字体还在装」那一段:那时主线程
// 读 dict() / entry_count() / prefix() 是安全的(这三样只碰 mdx,和装字体那段不相交)。
// 界面层的规矩:搜索屏门控看 ready(),词条屏门控看 busy()。
namespace ui_dict {

// 打开一部词典。异步。viewport 和 font_px 就是词条视图的排版参数 —— 和 relayout()
// 同一个意思,只是这里连字形都要重新装一遍。已经在忙就别再喊了(调用方先问 busy())。
void open(const dict::Dictionary &d, int width, int height, int font_px);

// 查一个词条。异步。查不到不是错误,是「没有这个词」(error() 仍为空)。
void lookup(const std::string &key);

// 视口/字号变了重排。异步。
void relayout(int width, int height, int font_px);

// 退出前收尾。不 join 工作线程 —— 退出路径上等十几秒的字体装载没有意义,
// 进程一死内核替我们收干净。
void shutdown();

// 后台有活在跑。为真时界面只能画加载态(索引那段)或者只能读 mdx 那三样(字体那段)。
bool busy();
// 正在干什么(「打开索引」「装载内嵌字体」…)。忙碌时给加载态当进度文案。
const std::string &stage();
// 打开失败的原因;成功或还没打开时是空串。
const std::string &error();
// 索引好了,搜索屏能用了(打字、列候选)。注意这**不**等于能查词 —— 见 fonts_ready()。
bool ready();
// 内嵌字体也装完了,词条屏能查能画。ready() 之后还要等这一段;中间那几秒搜索屏
// 照常用,进了词条屏才看得到加载态。
bool fonts_ready();

// 词典会话本体。取来读(画一屏、问候选、问版面高度);busy() 为真时只准碰
// dict() / entry_count() / prefix() 这三样(而且只有在 ready() 为真之后)。
// 还没打开过、或者索引都还没建好,返回 nullptr。
dict::Session *session();

// 正在查(或刚查完)的词条名。加载态要显示「正在查「一」」,而那一刻 busy() 为真、
// session() 还不能问,所以这里单独留一份名字。
const std::string &pending_key();

// 上一次查词查到了没有。查不到不是错误(不是 error()),界面对它的处理是
// 「没有「××」这个词」。还没查过、或者刚换完词典,都是 true。
bool lookup_found();

// 上一次查词「读不出来」的原因(LZO/加密的正文、@@@LINK 成环、文档建不起来…)。
// 空串 = 就是没这个词。非空时界面该把这句话原样念给用户,而不是说「没有」。
const std::string &lookup_error();

// 当前正文字号。同样是镜像 —— 按了「+」的那一刻界面就要把新字号显示出来,而那时
// 重排还在后台跑。
int font_px();

// 系统字体目录(设备上就 ~/.fonts 一处,其余是主机上跑测试时才有)。
std::vector<std::string> font_dirs();

}  // namespace ui_dict

}  // namespace dictapp
