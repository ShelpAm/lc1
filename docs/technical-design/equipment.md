# 装备与手持物品

本文记录当前实现。资源来源见[资源目录](../game-design/resources/README.md)，背包计数和容量见[背包](inventory.md#当前实现)。

盾牌（9）占用 Shield 槽，长矛（1010）与弓（1004）占用主手。主动举盾和被动格挡见[近战规则](character.md#近战命中受击与死亡)，编队射击与协同见[编队操作](../game-design/party.md#编队操作)。

## 物品、装备与武器的定义

`ResourceDefinition` 保存通用编号、名称、分类、克重及可选的[分解收益](../game-design/装备分解.md#分解配置)。
编号到定义的解析统一走 `resources/catalog.hpp` 的 `find_resource(keyid)`；世界不再另存资源注册表。
`equipments.yaml` 与 `weapons.yaml` 分别提供防具属性和手持物品属性，记录的 `keyid`
就是同一个资源编号，不再使用独立编号空间。例如 ResourceDefinition 4 是铁头盔，Equipment 4 提供 Head 与护甲；
手电筒是 ResourceDefinition 1005，Weapon 1005 提供使用行为和模型。
所有附加定义必须能解析到 ResourceDefinition，同一资源不能同时有防具和武器定义；在存档入口一次校验。

Equipment 与 Weapon 都由世界拥有并供角色共享借用，不是单件物品实例。
按照 [composition 约定](code-layout.md#类型命名)，Weapon 直接拥有 `WeaponDefinition`，
通过 `definition()` 提供只读借用；具体武器通过 virtual `use()` 提供行为。
当前没有独立的武器实例 state，因此不创建空的 `WeaponState`。
没有耐久、词缀或绑定差异时，不额外创建 ItemId。

防具按 Head、Body、Foot 放入槽位，角色只有一个 `Weapon* main_hand`，没有武器槽位 map。
`Weapon` 是具有虚析构和 `use(Character&) const` 的抽象基类，
`MeleeWeapon`、`RangedWeapon`、`Flashlight`、`Torch` 分别实现使用行为。角色只调用当前主手的 `use()`；
近战派生类请求角色开始攻击，手电筒请求切换开关，冷却、攻击进度和灯光状态的归属见 [Character](character.md#数据归属)。
`WeaponAction` 只用于存档类型判别和表现元数据，世界装配时一次创建对应派生类，不参与角色的使用行为分派。
世界装配时将 `Weapon::definition()` 显式复制到 `WorldDefinitions`，snapshot 共享该只读 catalog；
生命周期见 [代码边界](code-layout.md#固定步长模拟与线程交换)。`Loadout` 借用世界拥有的装备和武器，snapshot 中的槽位只保存资源 ID，UI 和表现层用这个 ID 查询属性和模型。
`WeaponKind` 从定义类型推导为近战、远程、工具，不额外保存可变分类；工具暂无共同实现，不建立空的 Tool 中间类。
弓（1004）、短弓（1011）、长弓（1012）、反曲弓（1013）和弩（1014）共用箭矢（12）、破甲箭（13）和宽刃箭（14）。在背包中选择箭种并点装备，优先使用该箭种。用完后按普通箭、破甲箭、宽刃箭的顺序自动切换。

选择木材可用 1 木材制作 10 支普通箭。查看可管理队员的背包时点补给，将玩家当前选用的箭转交给该队员，一次最多 10 支。朝向落地或嵌入物体的箭按 F 拾取。插在活人或其盾牌上的箭要等角色死亡后才能回收。

默认存档 01 玩家背包为 24 kg，包含五种弓弩、30 支普通箭、破甲箭和宽刃箭各 8 支。三名弓手各带 30 支普通箭和备用剑。小队和旅店的盾兵穿有胸甲和靴子。详见[弓与箭矢](character.md#弓与箭矢)。

## 穿戴与卸下

UI 从快照读附加定义并发送 `EquipmentRequest`，GameSession 经 Connection 提交到模拟线程。
玩家可以管理自己，队长还可以管理本队的非玩家普通成员。人物面板和 GameWorld 共用 `Party::can_manage_equipment()` 判断这层关系。GameWorld 在执行命令时使用当前 tick 的玩家绑定和队伍名册。
`Character::equip()` 和 `unequip()` 协调换装。`Loadout` 从目标角色自己的背包扣一件，将旧装备退回同一背包，然后更新槽位。只有成功更换或卸下主手才打断当前攻击。
数量不足、容量不足或死亡时拒绝，背包与槽位都不改变；请求只消费一次。

弓手临时换用近战武器时，`Loadout` 在换装成功后记住退入背包的弓。换回弓、手动更换或卸下主手成功时清除记录，失败的请求保留原记录。弓已不在背包时不会自动换回。

重量上限仍表示背包容量，穿戴中的物品不计入背包；卸下和换装需容得下退回物品。
人物面板按目标角色的背包预览换装和卸下。选中手电筒时，预览会先腾出手电筒占用的容量，再判断能否放回原来的主手物品。按钮和 simulation 使用同一项背包操作，放不下时按钮禁用并显示原因。背包物品的丢弃见[丢弃与拾取](../game-design/drop-and-pick-up-resource.md#当前实现)。转移和预设尚未实现。
铁盔（资源 4）的穿戴、背包预览和掉落共用 `models/equipment/iron-helmet.glb`。穿戴和[掉落](save-data.md#主动丢弃物品)均按角色自身的半身宽适配，上下马不改变铁盔尺寸。穿戴实例优先使用角色的 `Eyes` 挂点，缺少该挂点时使用 `Head` 或身体眼高。第一人称隐藏观察者自己穿戴的铁盔。
其他防具暂未挂载外观。
存档保存背包数量与已装备资源编号，迁移细节见 [存档](save-data.md)。

## 手电筒

手电筒占用唯一主手槽，初始关闭，左键按下切换一次开关，不挥砍、不造成伤害。
换装、卸下或死亡后不发光；开关状态写入存档，攻击进度不保存。
`builtin:flashlight` 由 CPU 代码生成筒身与镜片，无外部模型依赖。
CharacterPresentation 为每个角色生成对应模型与聚光灯，只在该角色装备手电筒且开灯时启用，
从手中模型的镜片位置发光，方向随角色观察方向（含俯仰），不固定绑定本地观察者。
新模板的初始背包包含一支手电筒，已有存档不补发物资。

此前的可选属性块、堆叠上限及总负重提案已被当前方案替代，原文保存在
[历史提案](../history/items-optional-equipment-proposal-2026-11-10.md)。

## 火把

火把是 ResourceDefinition / Weapon 1006，占用唯一主手槽，装备即燃烧；左键不挥砍或切换开关。
卸下、换装或死亡时火焰与照明关闭。不消耗燃料，不增加持久开关状态；存档保存已装备的资源编号。
模板的初始背包提供一支，已有存档不补发。`builtin:torch` 生成木柄与燃烧头，
火焰和照明实现见 [光照](lighting.md#火把)。
