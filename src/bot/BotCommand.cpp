#include "bot/BotCommand.h"

#include <cstdlib>
#include <vector>

namespace lamium::bot {

namespace {

std::vector<std::string_view> split(std::string_view s) {
    std::vector<std::string_view> out;
    std::size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
        std::size_t j = i;
        while (j < s.size() && s[j] != ' ' && s[j] != '\t') ++j;
        if (j > i) out.push_back(s.substr(i, j - i));
        i = j;
    }
    return out;
}

bool is(std::string_view w, std::initializer_list<std::string_view> names) {
    for (auto n : names)
        if (w == n) return true;
    return false;
}

// 一次 / 连续 / 每 N 刻
bool parseRepeat(std::string_view w, int &interval) {
    if (is(w, {"once", "一次", "1次"})) {
        interval = 0;
        return true;
    }
    if (is(w, {"c", "continuous", "hold", "连续", "一直"})) {
        interval = 1;
        return true;
    }
    if (w.empty() || w.size() > 5) return false;
    int v = 0;
    for (char ch : w) {
        if (ch < '0' || ch > '9') return false;
        v = v * 10 + (ch - '0');
    }
    if (v < 1 || v > 12000) return false;
    interval = v;
    return true;
}

std::size_t utf8Length(std::string_view s) {
    std::size_t n = 0;
    for (unsigned char ch : s)
        if ((ch & 0xC0) != 0x80) ++n;
    return n;
}

}  // namespace

bool validName(std::string_view name) {
    if (name.empty() || utf8Length(name) > 16) return false;
    if (is(name, {"all", "全部"})) return false;
    // 这些写在名字的位置会当成指令，叫这个名字的假人就指挥不了
    if (is(name, {"panel", "面板", "help", "帮助", "?", "list", "列表", "spawn", "生成", "召唤"})) return false;
    for (unsigned char ch : name)
        if (ch < 0x21 || ch == 0x7f || ch == '"' || ch == '\\' || ch == '@') return false;
    return true;
}

Command parse(std::string_view text) {
    Command c;
    while (!text.empty() && (text.front() == ' ' || text.front() == '/')) text.remove_prefix(1);
    auto w = split(text);
    if (w.empty() || !is(w[0], {"bot", "假人"})) return c;
    if (w.size() == 1 || is(w[1], {"panel", "面板"})) {
        c.verb = Verb::Panel;
        return c;
    }
    if (is(w[1], {"help", "帮助", "?"})) {
        c.verb = Verb::Help;
        return c;
    }
    if (is(w[1], {"list", "列表"})) {
        c.verb = Verb::List;
        return c;
    }
    if (is(w[1], {"spawn", "生成", "召唤"})) {
        c.verb = Verb::Spawn;
        if (w.size() >= 3) {
            if (!validName(w[2])) {
                c.verb = Verb::Bad;
                c.error = "名字不行：1~16 个字，不能有空格和 @，也不能叫 all、list 这些指令里的词";
                return c;
            }
            c.name = std::string(w[2]);
        }
        if (w.size() > 3) {
            c.verb = Verb::Bad;
            c.error = "用法：/bot spawn 名字";
        }
        return c;
    }
    if (w.size() < 3) {
        c.verb = Verb::Bad;
        c.error = "用法：/bot 名字 动作（/bot help 看全部动作）";
        return c;
    }
    c.target = std::string(w[1]);
    if (c.target == "全部") c.target = "all";
    const std::string_view v = w[2];
    const std::size_t extra = w.size() - 3;
    auto noArgs = [&](Verb verb) {
        c.verb = extra == 0 ? verb : Verb::Bad;
        if (extra) c.error = "这个动作不带参数";
    };
    auto repeat = [&](Verb verb) {
        c.verb = verb;
        if (extra == 0) return;
        if (extra > 1 || !parseRepeat(w[3], c.interval)) {
            c.verb = Verb::Bad;
            c.error = "次数写法：不写 = 一次，连续（每刻），或者 20 = 每 20 刻（1 秒）";
        }
    };
    if (is(v, {"kill", "remove", "删除", "删"})) noArgs(Verb::Kill);
    else if (is(v, {"tp", "传送", "过来"})) noArgs(Verb::Tp);
    else if (is(v, {"look", "看"})) noArgs(Verb::Look);
    else if (is(v, {"lookme", "看我"})) noArgs(Verb::LookMe);
    else if (is(v, {"attack", "攻击", "打"})) repeat(Verb::Attack);
    else if (is(v, {"use", "使用", "用"})) repeat(Verb::Use);
    else if (is(v, {"jump", "跳"})) repeat(Verb::Jump);
    else if (is(v, {"stop", "停", "停下"})) noArgs(Verb::Stop);
    else if (is(v, {"drop", "丢"})) noArgs(Verb::Drop);
    else if (is(v, {"dropall", "全丢"})) noArgs(Verb::DropAll);
    else if (is(v, {"respawn", "复活"})) noArgs(Verb::Respawn);
    else if (is(v, {"move", "走"})) {
        c.verb = Verb::Move;
        const std::string_view d = extra == 1 ? w[3] : std::string_view{};
        if (is(d, {"forward", "前"})) c.moveZ = 1.f;
        else if (is(d, {"back", "后"})) c.moveZ = -1.f;
        else if (is(d, {"left", "左"})) c.moveX = 1.f;
        else if (is(d, {"right", "右"})) c.moveX = -1.f;
        else {
            c.verb = Verb::Bad;
            c.error = "用法：/bot 名字 move 前/后/左/右（停下用 stop）";
        }
    } else if (is(v, {"slot", "格"})) {
        c.verb = Verb::Slot;
        if (extra == 1 && w[3].size() == 1 && w[3][0] >= '1' && w[3][0] <= '9') {
            c.slot = w[3][0] - '1';
        } else {
            c.verb = Verb::Bad;
            c.error = "用法：/bot 名字 slot 1~9";
        }
    } else {
        c.verb = Verb::Bad;
        c.error = "不认识的动作：" + std::string(v) + "（/bot help 看全部动作）";
    }
    return c;
}

const char *helpText() {
    return "/bot —— 打开假人面板（/bot help 看指令）\n"
           "/bot spawn 名字 —— 在你脚下生成假人\n"
           "/bot list —— 列出假人\n"
           "/bot 名字 kill / tp / look / lookme / stop / respawn\n"
           "/bot 名字 attack / use / jump [连续 | 每几刻]\n"
           "/bot 名字 move 前/后/左/右\n"
           "/bot 名字 slot 1~9 / drop / dropall\n"
           "名字写 all = 全部假人";
}

}  // namespace lamium::bot
