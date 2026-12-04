# 出厂预设构思（草稿，2026-11-19）

状态：只是构思，没写进插件，等用户挑。名字用英文（界面是英文），说明用中文。

---

## 0. 先定的几条原则

1. **单音乐器，"和声"靠插件自己的东西做出来。** Tyndall 一次只弹一个音，所以垫音、合唱类的预设不能靠和弦，要靠：棱镜（Prism 的三度 + 五度等组合）、共鸣弦调成"当前和弦"、彩色玻璃的和弦、Classic 多频带各自走、A/B 两轨叠在一起。每个预设的说明里写清"一个键就是一整片"。
2. **素材决定一半的声音，所以预设分两种：**
   - **配方**（只存参数）：套到用户自己的任何素材上都能用，名字前不加记号。这是大头，因为它不受素材版权限制，也最能体现"拖进你自己的声音"这个卖点。
   - **完整音色**（参数 + 素材）：开箱即响，用于第一次打开的人和演示。素材必须是自己录 / 自己合成 / CC0 的（插件打算按 AGPLv3 开源，素材要能一起公开）。
3. **8 个宏统一排法**（每个预设都照这个顺序，用户换预设不用重新认旋钮；某个预设用不到的位置可以换成它自己的特色，但名字照写）：

   | 宏 | 名字 | 一般带着什么 |
   |---|---|---|
   | 1 | Shape | 颗粒形状（竖 = 颗粒感，横 = 频谱马赛克） |
   | 2 | Motion | 播放头速度 / 运动量 / LFO 速度 |
   | 3 | Space | 远近、雾的浓度、Width |
   | 4 | Texture | 总随机度、密度、抖动 |
   | 5 | Character | 这个预设的招牌效果（棱镜、井、故障、玻璃……）的量 |
   | 6 | Tone | 滤波截止 / 剥离 |
   | 7 | A ↔ B | 两轨比例（只有一轨时换成 Follow） |
   | 8 | Wild | 把它推向"不在调上 / 故障 / 失控"的一端 |

4. **调制轮默认接宏 5 或宏 8**，触后接 Texture。这样在键盘上就能"演"，不只是按住。
5. **CPU**：每个预设在"最密颗粒 × 故障全开"那类组合上避开（颗粒工作量上限 1700 会让它变稀）。重的预设在名字后不标，但说明里写"偏重"。

---

## 1. 起步 / 工具（INIT & TOOLS）——每个人第一个会用的

| 名字 | 一句话 | 关键设置 | 素材 |
|---|---|---|---|
| Init | 什么都没开，听到的就是素材本身按调吸附后的样子 | Shape 中间、随机度低、效果全关 | 任何 |
| Clean Sampler | 当一个普通采样器用：按键 = 调内移调，音色不变 | Shape 最竖、密度高、抖动 0、瞬态保护 100 %、Follow 0 | 任何有音高的 |
| Freeze Frame | 按住就把那一刻冻住，拧 Position 在素材里"拖着走" | 播放头 Hold、Shape 偏横、长颗粒 | 任何 |
| Slow Scan | 极慢地把一段素材读完，变成一条长氛围 | Speed 很低、速度同步 = 16 小节、轻雾 | 长素材、乐句 |
| Key Fixer | 把一段不在调上的素材"拉进"你的调里，听起来仍像原声 | 吸附 100 %、吸附速度 ~60 ms（保留颤音）、Shape 竖 | 人声、独奏乐器 |
| Shape Sweep (demo) | 宏 1 从竖拧到横，听颗粒 → 马赛克的连续变化，用来演示招牌控制 | 宏 1 = Shape 全程、其他全关 | 任何 |

---

## 2. 氛围与垫音（AMBIENT & PADS）——影视铺底、氛围音乐、冥想

| 名字 | 一句话 | 关键设置 | 素材 |
|---|---|---|---|
| Tyndall Haze | 招牌：光锥打进雾里，一个键一整片带和声的光 | Shape 横、棱镜 3rd + 5th、雾浓、场景 Tide | 弦乐、合成器长音 |
| Cathedral Dust | 尘埃在高处慢慢下落，越落越暗 | 流动 = 下落、共鸣弦调内长余音、雾尾巴入调 | 合唱、管风琴 |
| Glass Choir | 一个人的声音变成彩色玻璃后面的一整个合唱 | 棱镜 3rd + 5th + 8ve、玻璃 Colour（元音 a / o）、Width 大 | 人声（一个长音就够） |
| Northern Lights | 各层像极光一样各自飘动、错开 | 运动 Drift + Stagger 高、Clock Free、Classic、速度曲线倾斜 | 合成器、钟 |
| Underwater | 远、暗、慢慢呼吸 | 远近拉到最远、滤波低通、运动 Breathe、Flow 下落 | 任何 |
| Still Air | 几乎不动的一片，给对白下面铺 | 场景 Still、随机低、Shape 横、Tone 偏暗 | 弦乐、Pad |
| Sunrise Swell | 按住慢慢亮起来：从暗、远、窄到亮、近、宽 | 调制包络 → 远近 / 截止 / Width，起音很慢 | 任何长音 |
| Tape Memory | 像旧磁带里的回忆：略走调、略抖、偶尔跳一下 | 吸附速度慢、抖动大、Crush In key 低几率、跳读低几率 | 钢琴、吉他 |

## 3. 影视与游戏配乐（SCORE）——张力、恐怖、奇幻、科幻

| 名字 | 一句话 | 关键设置 | 素材 |
|---|---|---|---|
| Dread Below | 低频被黑洞吸进去，一直往下掉 | 井 Black hole、Shape 中、低通、慢 LFO → Pull | 大提琴、低音铜管、鼓 |
| Falling In Key | 往下坠但始终在调里，适合悬疑但要有调性的段落 | 井 Fall in key、房间预设 Falling | 弦乐、钢琴 |
| Rising Tension | 一个键 = 一个上升过渡，宏 2 控制多快 | Flow 上升、调制包络 → 密度 / 截止 / 棱镜量 | 任何 |
| Haunted Room | 声音在房间里绕你转、忽远忽近、偶尔回头 | 运动 Orbit + Doppler、雾、倒放概率 | 人声、八音盒 |
| Spell Cast | 奇幻游戏的施法：起音一闪，后面一片发光的尘 | 起音另走一路（近、正中）、各层 Bloom、玻璃 Shift In key | 钟、钢片琴、铃 |
| Alien Signal | 外星信号：走调的金属感、会"说话"的玻璃 | 泛音拉伸 Free、玻璃 Talk、LFO 随机阶梯 → 元音 | 人声、合成器 |
| Frozen Time | 子弹时间：一切停住，只有颗粒在原地闪 | Hold、随机散布大、瞬态保护 100 %、雾 | 任何动作声 |
| Heartbeat Space | 节奏但不是鼓：心跳一样的远近呼吸 | 运动 Breathe 对齐小节、Clock Free、密度同步 1/4 | 低音、鼓 |

## 4. 电子音乐制作（PRODUCTION）——节奏、IDM、Lo-fi、Techno

| 名字 | 一句话 | 关键设置 | 素材 |
|---|---|---|---|
| Grain Stutter | 按拍回跳的 stutter，弹一个音就是一段律动 | 播放头按拍重新起跳 1/8、密度同步、Shape 竖 | 鼓 loop、人声乐句 |
| Ratchet Rain | 每颗颗粒自己掷骰子连打，像雨打在铁皮上 | 故障 Ratchet、Shape 竖、短颗粒、Pan 散开 | 打击乐、拨弦 |
| Broken Radio | 降采 + 拉链 + 跳读，坏掉的收音机 | Crush Free、Zip Free、Skip 1.5 s、窄 Width | 人声、电台、任何 |
| Lo-fi Keys | Lo-fi Hip-hop 的钢琴：略走调、略暗、有灰尘 | Crush In key 低、低通、吸附速度慢、轻 Tape 抖动 | 钢琴、电钢 |
| Techno Drone | 一个音拖一整段，里面一直在动 | Classic、速度曲线弯曲、慢 LFO → Shape、井 Sink 轻 | 合成器、噪声 |
| Spectral Bass | 低音也能颗粒化：底部稳，上面闪 | Classic、低频带定格曲线、高频带随机大、起音保护 | 贝斯、808 |
| IDM Shatter | 碎玻璃 + 跳读，每一下都不一样 | 玻璃 Shatter、Skip、随机种子不固定 | 任何 |
| Pluck Machine | 把任何素材变成短促的调内拨弦 | ADSR 短、Shape 竖、共鸣弦短余音、调内激励 | 任何 |

## 5. 流行与人声（POP & VOCAL）——点缀、过渡、ear candy

| 名字 | 一句话 | 关键设置 | 素材 |
|---|---|---|---|
| Vocal Shimmer | 人声后面一层亮的光，混音里垫在副歌下 | Shape 横、高通、棱镜 5th + 8ve、Width 大、Flow 上升 | 人声 |
| One-Voice Choir | 单个人声 → 合唱（跟 Glass Choir 比，更干、更近，用于流行） | 棱镜 3rd + 5th、雾少、近 | 人声 |
| Vocal Chop Keys | 人声切成一个个调内音节，按键就是切片 | Retrig、Shape 竖、密度同步、瞬态吸附 | 人声乐句 |
| Riser / Downlifter | 过渡用：宏 2 推上去是上升，拉回来是下降 | 宏 2 双向：Flow + 截止 + 密度 + Speed | 任何 |
| Ear Candy Sparkle | 只在高处闪几颗，不抢主旋律 | 密度低、只留高层（层音量曲线）、Bloom、Pan 散开 | 钟、铃、人声 |
| Reverse Bloom | 倒放的绽放，副歌前一拍 | 倒放概率高、包络倒放型、Bloom | 任何 |

## 6. 音效设计（SOUND DESIGN）——UI、游戏、广告

| 名字 | 一句话 | 关键设置 | 素材 |
|---|---|---|---|
| UI Glimmer | 界面提示音：短、亮、在调里，不同键 = 同一家族的不同提示 | 短 ADSR、Shape 竖、调内激励、近 | 钟、玻璃杯 |
| Whoosh Cloud | 颗粒从左扫到右，带多普勒 | 场景 Pendulum、Doppler、噪声跟随 | 风声、呼吸、噪声 |
| Sci-Fi Door | 机械 + 移频的开门声 | 玻璃 Shift Free、Zip Free、短 | 金属、机械录音 |
| Magic Sparkle | 魔法粉尘，宏 8 让它失控 | Bloom + Swarm、玻璃 Frost In key、高通 | 铃、风铃 |
| Impact Tail | 给打击声加一条有调的尾巴 | 起音另走一路（干）、各层走共鸣弦 + 雾长尾 | 鼓、撞击 |
| Black Hole | 被吸进去的那几秒，越来越慢、越来越低 | 井 Black hole 最强、Flow 下落、包络 → Pull | 任何 |

## 7. 现场演奏（PERFORMANCE）——宏多、调制轮/触后有大作用

| 名字 | 一句话 | 关键设置 |
|---|---|---|
| Wheel Morph | 调制轮从 A 推到 B，左手渐变音色 | 调制轮 → A ↔ B + Shape |
| Pressure Glitch | 按得越重故障越多 | 触后 → 四个故障的几率 |
| Live Scrubber | 宏 2 当唱片拨，在素材里前后拖 | Hold、宏 2 = Position 全程 |
| Eight Scenes | 8 个宏各是一个"场景开关"（雾、井、棱镜、故障……）| 每个宏只带一个效果的开关 + 量 |
| Breathing Pad | 不同力度 = 不同远近（不是音量）| 力度 → 远近 / 截止（用调制，不改"力度定远近"的原则：这里是预设自己连的）|

## 8. 实验与声音艺术（EXPERIMENTAL）

| 名字 | 一句话 | 关键设置 |
|---|---|---|
| Strip To Bone | 只剩骨架：去掉一切只留最核心的分音 | 剥离 Skeleton 高 |
| Shadow Self | 只剩影子：骨架拿掉后剩下的那层气声 | 剥离 Shadow 高、雾 |
| Out Of Key | 一切都不在调上：拉伸 Free、降采 Free、玻璃 Shift Free | 宏 8 默认推满 |
| Sixteen Lights | 16 层，每层一种运动，满屏的光 | Modern 16 层、每层不同运动、Stagger 高 |
| Metal Garden | 拉伸后的金属泛音 + 共鸣弦，敲击感的花园 | 拉伸 Free 高、共鸣弦调内、Shape 竖 |
| Infinite Read | 一直往前读，永远不重复（Free 时钟 + 不固定种子） | Global sync + 不按键也走、慢速 |

## 9. 冥想与疗愈（WELLNESS）——长、不刺耳、无突变

| 名字 | 一句话 | 关键设置 |
|---|---|---|
| Slow Breath | 约 12 秒一吸一呼（每分钟 5 次呼吸）的远近 | Breathe 慢、低通、随机低 |
| Singing Bowl | 颂钵式的长共鸣 | 共鸣弦长余音、调内激励、Shape 横 |
| Rain Window | 窗外的雨 + 远处的调内和声 | 噪声吸附中等、Ratchet 极低几率、雾 |
| Night Drift | 几乎听不出在变，适合助眠 | 速度极低、Clock Free、Drift、Tone 暗 |

---

## 10. 完整音色（带素材）要准备的素材

带素材的预设需要我们自己有的素材。建议准备 10–12 段，每段 10–60 秒，每段配 2–4 个预设：

| 素材 | 适合 | 怎么来 |
|---|---|---|
| 一个人声长音（"啊"、"呜"） | Glass Choir、One-Voice Choir、Alien Signal | 自己录 |
| 一句人声乐句 | Vocal Chop Keys、Broken Radio | 自己录 |
| 钢琴几个和弦 | Lo-fi Keys、Tape Memory、Falling In Key | 自己录 / 用免费钢琴采样渲染（要看许可） |
| 弦乐长音 | Tyndall Haze、Still Air | 免费许可的弦乐库渲染 |
| 钟、风铃、玻璃杯 | Spell Cast、UI Glimmer、Magic Sparkle | 自己录（最容易，手机就行） |
| 风声 / 雨声 | Whoosh Cloud、Rain Window | 自己录 / CC0 |
| 鼓 loop | Grain Stutter、Ratchet Rain | 自己做 |
| 合成器长音 | Northern Lights、Techno Drone | 用免费合成器自己渲染（安全） |
| 金属撞击 | Metal Garden、Sci-Fi Door | 自己录（锅、铁片） |
| 低音 | Spectral Bass、Dread Below | 合成器渲染 |

---

## 11. 要用户定的

1. 总数和比例：建议第一批 **约 40 个**（配方 ~28 + 完整音色 ~12），以上清单 60 多个里挑。
2. 素材从哪来（自己录 / 我用插件自己的合成器渲染测试音 / CC0）。
3. 宏的统一排法（第 0 节表）同不同意。
4. 分类：按"场合"（本文的 1–9）还是按"声音类型"（Pad / Pluck / Texture / FX / Rhythm）——也可以两个都做成标签。
