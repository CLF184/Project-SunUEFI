# D 方案执行手册（Claude Code）

## 当前进度

本分支已实现 D。接手时先验证现有代码，避免重复实施。模块安装重启后须通过 WebUI 重新导入原版 AuxOS。平板尚未试启动。B 回退包见 [B 预发布](https://github.com/CLF184/Project-SunUEFI/releases/tag/windows-auxos-v1.0.0-efi-smmu)。

- 只在 B 已选贴尾地址且参数有空间时尝试 D。用最终目标区构建新树，原树在固定暂存区保持不变。唯一标记页为旧暂存区首个 4 KiB 页 0xb0000000。D 构建失败则复制原树，保留 B 的地址决定。命令行空间不够时不追加诊断参数。
- 离线构建使用 bash build.sh uefi。测试依赖 cc、libfdt 和 zlib 开发库，设置 PIANO_DTB 为原始 Piano DTB 文件路径后运行 python3 -m unittest tests.unit.test_auxos_bitmap tests.unit.test_auxos_tail_dtb tests.unit.test_package_auxos_boot。本次 15 项通过，含真实 DTB 样本，不能替代平板启动验证。
- D ZIP 仅变更 B 的 EFI 模板。QEMU 运行 ARM64 转换器后，生成的 EFI 为 43926016 字节，去除各自模板后的载荷与 B 逐字节相同。D ZIP 的 SHA-256 为 1d210aba2a4ca0176db6c7cefdcc094dd2540f3d4701b5e4f3ae8bd79fc11995。

## 目标和边界

基线为 B 的 c2c951f571555b969b162a8e8fba554e31b9b28e。仅在 windows-auxos-v1.0.0-dtb-unusable 分支改 SunUEFI。保留 B 的动态 DTB、SMMU、USB、Gunyah 和 WebUI 手动安装流程。不要改 AuxOS 内核、Windows、BOOT 内嵌策略或设备文件。无设备写入授权。不得提交本地日志、密钥、镜像、构建产物。发布由主执行者处理。

B 单次首次 GetMemoryMap 查询 249 条，填充 254 条，48 B/条，三页仅剩 96 B。旧样本 246→260 和 250→258。D 实验评估完整位图是否改善首次填充余量。compact 的内部目标 464、上限检查 512，并不保证规避 256 条边界。AXRM、页分配和启动时序也可能改变。

## 实施顺序

1. 阅读 uefi/components/product-support/Applications/AuxOsBoot/AuxOsBoot.c 的 AuxMemory、TailDtb、FdtPack 和 RawEnter。格式依据 BigfootACA/AuxiliaryOS 931015740050966e0837d7ffed69ef3fb8fd3766 的 include/kernel/mm/unusable.h 和 kernel/mm/unusable.c。参考 kernel/uefi/domain/physical-map.c。不能把 Android 原系统位图复制到冷启动。
2. 在 AuxMemory 完成 /memory/reg 替换后、FdtPack 之前处理。仅针对 Piano 冷启动。已有 auxiliaryos,kexec-handover 或 auxiliaryos,unusable-memory 属性时不得覆盖，也不自行创建 kexec 标记。不要触碰真实保留区或改写内存分区。
3. 从最终内存节点的 64 位大端 base/size 对生成范围。忽略零长度，检查溢出，起始向下、结束向上覆盖边界页，排序并合并重叠或相邻页范围。范围外页被判不可用，禁止截断或生成单页范围冒充全图。最多 64 个范围，任何容量或格式错误退回 B。
4. 在 /chosen 添加 auxiliaryos,unusable-memory。24 B 头依次为大端 u32 魔数 0x4158554d、版本 2、4096、范围数、CRC、0。范围表逐项大端 u64 基址及页数。位连续拼接，每字节低位在先。总字节数 24+16*N+ceil(总页数/8)。CRC 字段清零后对完整属性计算 IEEE CRC32，再大端回填。属性只保证 4 字节对齐。使用安全的非对齐访问。
5. 仅标记一个可证明可牺牲的完整 4 KiB 页，例如已获 Destination 验证的固定 DTB 暂存区首个空闲页，仅在 DTB 已确定贴尾且不会再使用原暂存区时使用。须确认在完整 RAM 内，避开内核、最终 DTB、加载器、来源 FDT、initrd、保留区及启动期工作区。若无法证明安全，退回 B，不能猜地址。只在确实贴尾后交接带位图的树。
6. 动态计算空间。约 24 GiB 需要约 768 KiB 位图，B 的 64 KiB 扩容不足。保留原 B 树，优先用独立工作缓冲构建 D，校验后再提交，避免失败污染 B。核查 2 MiB DTB 上限、Kernel 保留窗口、RAW_INITRD、RAM 边界和源树冲突。不可用大栈数组。退出服务前释放临时池，核对缓存刷新与 Trace 指针。预留日志参数 sun_um=1/0 表示是否采用 D，保留 sun_dtb 和 sun_smmu；不要截断原命令行。

## 验证及发布

- 离线测试实际 C 逻辑。至少覆盖不同 RAM 大小、乱序与相邻范围、非整页、CRC、单一置位、溢出、范围过多、无空间、已有位图及回退后原树不变。独立解码确认每个可用页都落入位图，并且仅一个不可用位。运行 python3 -m unittest tests.unit.test_auxos_tail_dtb tests.unit.test_package_auxos_boot 和新增测试。
- Ubuntu 构建前读取 /home/user/project/AGENTS.md。使用独立工作树和项目 bash build.sh uefi，不删除其他项目。模块基于 B 的普通 WebUI ZIP，仅替换 auxos/AuxOsBootTemplate.efi，核对权限和其余文件，确认无内嵌 IMG。用包内 ARM64 转换器验证原版 IMG 生成 EFI。任一步失败不得把 B 包当成 D 上传。
- 主执行者审阅后推送独立分支，用新标签 windows-auxos-v1.0.0-dtb-unusable 建立 prerelease，上传手册及验证通过的 D ZIP，核对 GitHub 摘要，标明是否经过实机。严禁移动 B 标签。
- 实机由用户安装、重启并在 WebUI 重新导入同一份 AuxOS。检查 sun_dtb=1、sun_um=1、mm-unusable、总内存、USB、5 条 SMMU。只标记 4 KiB 时日志可能按 MiB 取整为 0。若内存异常、CRC 错误或设备异常，停止 Windows 测试，重新装 B 模块并导入原镜像。备份 BOOT 与 ESP 并确保有恢复路径后再测试。
- A/B 对照每组至少 10 次同条件冷启动，记录首次 query、fill、实际所需字节、分配页数和桌面结果。efidiag5 有额外 3072 B 余量，按 ceil(query_count*48/4096)*4096-fill_count*48 估算原版余量，最终用原版复验。不可由一次成功宣称修复。
