// BotCommand.h —— 假人模组的 /bot 指令解析（和游戏无关，电脑上能测）
#pragma once

#include <string>
#include <string_view>

namespace lamium::bot {

enum class Verb {
    None,     // 不是 /bot 指令
    Panel,    // /bot 或 /bot panel：打开面板
    Help,     // /bot help
    Spawn,    // /bot spawn [名字]
    List,     // /bot list
    Kill,     // /bot 名字 kill
    Tp,       // 传送到我这
    Look,     // 看我准星的方向
    LookMe,   // 看着我
    Attack,   // 左键（打生物）
    Use,      // 右键（先跟方块/生物互动，不行就用手上的东西）
    Jump,
    Stop,     // 停下所有动作和移动
    Move,     // 往前后左右一直走
    Slot,     // 选快捷栏 1~9
    Drop,     // 丢手上那组
    DropAll,  // 丢快捷栏全部
    Respawn,
    Bad,      // 是 /bot 但写错了：error 里是提示
};

struct Command {
    Verb verb = Verb::None;
    std::string target;  // 假人名字，all = 全部
    std::string name;    // spawn 的名字（空 = 自动起名）
    int interval = 0;    // 攻击/使用/跳：0 = 一次，1 = 每刻（连续），N = 每 N 刻，-1 = 停掉这一项（面板用）
    float moveX = 0.f;   // 本地坐标：+x 左，+z 前
    float moveZ = 0.f;
    int slot = -1;       // 0..8
    std::string error;
};

// 名字：1~16 个字，不能有空格，不能叫 all、list 这些指令里的词
bool validName(std::string_view name);

Command parse(std::string_view text);

// 帮助（多行）
const char *helpText();

}  // namespace lamium::bot
