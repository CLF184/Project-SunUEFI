# AuxOS 单 EFI 启动

早期选择器选择 `WINDOWS` 后，固件从 ESP 加载 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。APK 输入直接把这个文件写成其自带的 AArch64 UEFI 内核 PE；旧 boot 镜像则写成包含加载器、内核、initrd 和 DTB 的引导应用。固件不再读取单独的 `auxos.bin`。

引导助手的启动页提供 Android、UEFI、Windows 三条路线。选择 Windows 并保存后，启动请求写入值 4，早期选择器默认选中 `WINDOWS`，倒计时结束直接进入 AuxOS。选择 UEFI 时仍按 Linux／启动菜单／固件设置的持久请求工作。切换 Windows 前，助手会检查 ESP 上是否存在 `\EFI\AuxiliaryOS\AuxOsBoot.efi`。

## 转换

输入不随产品和仓库分发。用户在引导助手维护页选择本地 AuxOS APK 或 Android boot v0 `auxos.img`，设备端 `android/native/piano-auxos-efi.c` 按输入格式选择对应解析路径并写入 ESP；`tools/build_auxos_efi.py` 是同一转换的 PC 版本。设备端按存储页镜像选择相同的范围查找所选文件：本地共享存储根目录、最多 32 层、不跟随目录符号链接，同名同大小的文件必须唯一。

APK 路径读取 `assets/asset-manifest.txt` 和 `assets/builtin/kernel.zst`，校验两者的 SHA-256 后用 zstd 解压，确认结果是 PE32+ AArch64 UEFI application，再原样输出为 `AuxOsBoot.efi`。内核自带的 EFI loader 会处理 UEFI 内存图、FDT、EFI framebuffer、内嵌 `/usr` initramfs 和 ExitBootServices，不需要外层 `SUNUEFI-AUXv1` 包装。旧 Android boot v0 镜像仍按原方式读取：

1. 取出 gzip 内核、cpio initrd、appended DTB 和 cmdline；
2. 解压 gzip 内核，限制内核、initrd 和 DTB 的大小；
3. 生成 `SUNUEFI-AUXv1` 头，`Version=2` 表示未压缩，记录各段偏移、大小和 SHA-256；单文件模式的两个偏移和大小都写 0，空段哈希写 SHA-256 空值；
4. 把载荷追加到 `AuxOsBootTemplate.efi` 的可加载 PE 节，更新节表和 `SizeOfImage`；
5. 输出单个 `AuxOsBoot.efi`。

生成 EFI 时，legacy boot 镜像路径从 cmdline 中移除原有的自动重启设置及其原因，写入 `panic=0 reboot_timeout=0`。APK 路径不修改内核；由于 APK 的原生 kexec loader 在运行时读取当前 Android 的 `/sys/firmware/fdt`，设备端安装脚本也在安装 APK 时复制该实时设备树，校验 FDT magic、`totalsize` 与文件大小后写入 ESP 根目录 `\dtb.dtb`。这与 AuxOS UEFI loader 在无 LoadOptions 时的固定回退路径一致，模块本身不携带静态 DTB。实时设备树会先禁用 `/chosen` 中 Android 上一轮遗留的 `linux,initrd-start/end`、`bootargs`、随机种子等属性名，避免 AuxOS 内嵌 initramfs 被陈旧的 Android initrd 指针覆盖。

脚本同时把 APK 当前默认 cmdline（`loglevel=6 panic=30 qcom_scm.download_mode=mini usb_gadget_functions=adb display_no_firmware_fb`）写入 ESP 根目录 `\cmdline.txt`，并从当前 Android 补齐 APK 原生 loader 同样保留的 `androidboot.slot_suffix`、`androidboot.serialno` 和 `msm_drm.dsi_display0`。AuxOS 的内嵌 initramfs 不依赖外部 initrd。旧 `img` 路径仍使用镜像内嵌的 DTB 和 cmdline。输入的 APK 或旧 boot 镜像更新后，需要重新导入或在 PC 上重新转换。

已知限制：实时 FDT 的 `/hypervisor/qcom,resource-manager-rpc` 节点携带的是安装时那一次 Android 启动的 Gunyah capability，重启到 SunUEFI 后不会自动更新。直接启动 AuxOS 时可能出现 `gunyah-vm: RPC ... result=22`。正确做法是在 SunUEFI 当前启动中应用 cold-boot Gunyah 资源，或在无当前资源时明确禁用 resource-manager；当前安装时 DTB 方案不伪造这些每启动变化的值。

PC 端需要先用 `./build.sh uefi` 生成模板：

```sh
python3 tools/build_auxos_efi.py AuxOS-release.apk \
  -o AuxOsBoot.efi --template artifacts/product/AuxOsBootTemplate.efi
```

产品构建只生成空的 `AuxOsBootTemplate.efi`；`./build.sh esp` 不预置带镜像的 `AuxOsBoot.efi`。

## 启动

1. 固件在 UFS 发布后找到产品 ESP，`LoadImage` 加载 `AuxOsBoot.efi` 并 `StartImage`；
2. APK 路径中，`AuxOsBoot.efi` 就是 AuxOS 内核的 PE32+ EFI 入口；内核自己的 UEFI loader 从 ESP 根目录 `\dtb.dtb` 读取安装时保存的实时设备树，从 `\cmdline.txt` 读取命令行，查找 EFI framebuffer、加载 FDT 指定的外部 initramfs（如有），并把 UEFI 内存图完整性信息写入 `/chosen`；
3. 内核调用 ExitBootServices 时，DxeCore 的 product exit hook 校验当前镜像正是已加载的 `AuxOsBoot.efi`，由 owner ledger 关闭 UFS、USB、输入和显示；
4. 旧 `img` 路径中，外层 `AuxOsBoot.efi` 扫描 `SUNUEFI-AUXv1` 头，校验并复制内核、initrd、DTB，修订 `/memory/reg`、选择面板和 Gunyah，设置 bootargs，再用同样的 owner ledger 退出并跳入内核；
5. 退出后进入 AuxOS。

应用缺失、载荷头无效或 SHA 不匹配时停在错误页，不会回退到其他镜像。
