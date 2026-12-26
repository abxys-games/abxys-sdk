# 多人和在线对战

两个人以上一起玩（合作、对战）的游戏，逻辑全部按席位写，同一套代码给对电脑、本地多人和在线对战用。

- game.json 里写 `netplay`，最多 4 个模式：

  ```json
  "netplay": {
    "modes": [
      {"id": "coop", "name": {"en": "Co-op", "zh": "合作闯关"}, "teams": 1, "team_size": [2, 4], "min_humans": 1},
      {"id": "duel", "name": {"en": "1v1", "zh": "1 对 1"}, "teams": 2, "team_size": [1, 1], "min_humans": 1}
    ]
  }
  ```

  `teams` 是几个队（合作是 1 个队），`team_size` 是每队最少、最多几个席位（全部不超过 8），`min_humans` 是至少几个真人，其余席位由游戏的 CPU 补。名字最多 10 个字。
- `game_init` 里 `gw_match_info(&m)`：返回 1 是一局对局，`m.seats` 个席位，`m.team[s]` 是队伍（按席位顺序连着分：前几个是 0 队），`m.kind[s]` 是 `GW_SEAT_HUMAN` / `GW_SEAT_CPU`，`m.data[s]` 是这个席位带进局的数据；返回 0 是单机，游戏自己定席位（对电脑时 0 号是玩家）。
- 每帧读 `gw_seat_held(s)`、`gw_seat_pressed(s)`；CPU 席位的键由游戏的 AI 出。`gw_held()` 永远是 0 号席位的。
- `m.me` 是本机的席位，**只能用来画**（镜头跟谁、状态栏显示谁），逻辑读了它，各台掌机会算岔。
- 有人断线或退出：`game_event` 收到 `GW_EVENT_SEAT_LEFT`（`arg` 是席位），再调一次 `gw_match_info`，它的 `kind` 变成 `GW_SEAT_LEFT`，交给 CPU 打完。
- 对局中 START 归系统（`gw_seat_held` 里没有 START 位），游戏不暂停；`m.flags & GW_MATCH_ONLINE` 时别画“START 暂停”。存档读到空（`gw_load` 返回 -1）、写了不落盘，纪录和成就不收：要带进局的东西（解锁到第几关）在单机时用 `gw_seat_data_set(data, len)` 写下，最多 16 字节。
- `game_update` 末尾 `gw_match_check(&state, sizeof(state))` 交出参与逻辑的状态：一个结构体，不放指针，开局时整块清零再赋值。
- 参与逻辑的状态只在 `game_update` 里改，`game_render` 只读：联网对局里系统常常只 UPDATE 不 RENDER（本机先猜着算、猜错回退重算，网络卡了追帧），在 RENDER 里改了逻辑状态，各台掌机就会算岔。
- 分出胜负（合作是这一关通关或全灭）就调 `gw_match_end(&r)`：之前最多演 3 秒结束画面，不等任何人按键；`r.place[队]` 是名次（从 1 起，平局名次相同），合作另填 `r.cleared` 和 `r.score`。联网的结果页、再来一局和离开由系统做，游戏不画自己的结果选项，也不在一局里接着打下一关。
- 对局里没有只等一个人的画面：选关、选坦克任何席位都能操作，先按的算；10 秒没有任何人按键就按选中的那一项开始（有人在挪光标就重新计时）。原因：谁都可能随时离开。
- **在线对战的入口在你的开始菜单里**：和闯关、无尽这些模式并列放一项“在线对战”（每个联网模式一项也行）。`gw_online()` 是 `GW_ONLINE_READY` 时能选，选了调 `gw_match_online(模式下标)`，系统接手匹配和房间（游戏随后被要求退出，打完系统再启动它，回到开始菜单）；是 `GW_ONLINE_UNBOUND` / `GW_ONLINE_OFFLINE` 时这一项变灰，写一句原因（“绑定掌机后能在线对战”“没联网”）；是 `GW_ONLINE_NONE`（G&W、`gw run`、`gw test`）时不显示。匹配、房间码这些界面由系统画，游戏不画。
- 测试脚本用 `match` 开对局，`press@1`、`hold@1`、`leave@1` 操作别的席位（见 `guide/tests.md`）。在桌面上和掌机一起试：`gw run --online <模式>`（要先把这个版本发布到 ABXYS）。
