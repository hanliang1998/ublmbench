# ublmbench —— UB 共享/借用内存基准测试套件

# 一、项目简介

本项目针对 UBS-mem 改造 lmbench，实现对共享/借用内存的带宽、时延等指标的测试。

- **特点1**：针对共享内存的特性，添加多种测试套，例如 pingpong 写时延测试等
- **特点2**：针对灵衢协议特点，添加多访存粒度测试，支持单次对不同大小内存的读写，例如 64B 等
- **特点3**：自动申请借用内存/共享内存，无需手动借入/借出

## 测试套概览

| 测试套 | 可执行文件 | 测试指标 | 适用内存类型 | 访存粒度 |
|--------|-----------|---------|-------------|---------|
| 带宽基准测试 | `bw_mem_ub` | 带宽 | 借用/共享 | 4B |
| 带宽基准测试（64B） | `bw_mem_ub_64B` | 带宽 | 借用/共享 | 64B |
| 读时延—指针追逐 | `lat_mem_rd_ub` | 读时延 | 借用/共享 | 8B~256B |
| 读时延—内存块遍历 | `traverse_lat_rd_ub_64B` | 遍历读时间 | 借用/共享 | 64B |
| 写时延—pingpong | `lat_mem_wr_ub_shm_64B` | 写时延（RTT） | 共享 | 64B |
| 共享内存有效性测试 | `ub_mem_demo` | 数据校验 | 共享 | - |

# 二、环境依赖

## 系统要求

- **操作系统**：推荐 openEuler 24.03 LTS SP3 或更高版本
- **硬件**：支持灵衢（UB）的超节点（TaiShan 500/950 SuperPod 或同等配备 UB CPU 的服务器），不是普通虚拟机
- **架构**：UB 测试套按 **aarch64** 编写；`bw_mem_ub_64B`、`traverse_lat_rd_ub_64B`、`lat_mem_wr_ub_shm_64B` 使用 LD64B/ST64B（`scripts/build` 在 aarch64 上加 `-march=armv8.7-a`）
- **节点**：共享内存带宽可在本机对另一 hostname 申请；pingpong 写时延需要 **两台** 已加入同一超节点的机器（先 server 后 client）

## 软件依赖

编译（`make` / `make ubs`）：

| 依赖 | 用途 | 安装方式 |
|------|------|---------|
| gcc、make | 编译 | `yum install gcc make` |
| libtirpc-devel | TI-RPC 头文件（`rpc/rpc.h`） | `yum install libtirpc-devel` |
| ubs-mem-shmem | UBSM SDK 头文件与 `libubsm_sdk.so` | `dnf install -y ubs-mem-shmem` |

运行 UB 测试套还需要（安装 `ubs-mem-shmem` 时包管理器通常会带上 Engine）：

| 依赖 | 用途 |
|------|------|
| `ubs-engine`、`ubs-engine-client-libs` | `ubse.service`、`ubsectl`、`libubse-client.so.1` |
| `ubsmd.service` | UBS Memory 守护进程；`systemctl status ubsmd` 的 Status 须为 `available` |
| 当前用户属于 `ubsmd` 组（建议同时加入 `ubse`） | SDK 才能连 `/run/matrix/memory/MxmAgentIpcServer` |
| `/var/run/ubse/ubse.sock` | ubsmd / SDK 访问 UBS Engine |
| `/dev/obmm`、`/dev/uburma*`、OBMM/UB 内核模块 | 导出/导入远端内存 |
| `audit-libs`（`libaudit.so.1`） | ubse 启动时 dlopen；缺失会导致 Engine 起不来 |

仅编译原版 lmbench（`make origin`）时不需要 ubs-mem SDK 和 UB 硬件。

# 三、编译

## 编译前准备

1. 若需编译 UBS 测试套（`make ubs`），先确认 `ubs-mem-shmem` 软件包已安装；仅编译原版测试套（`make origin`）时无需 SDK
2. 确认 `libtirpc-devel` 已安装：`rpm -q libtirpc-devel`
3. 在超节点上检查编译+运行环境（不申请内存、不改服务）：

```shell
bash scripts/envcheck.sh
# 只检查能否编译：
bash scripts/envcheck.sh --build-only
# 额外打印拓扑（给 -H / -T / -k / -u / -p 用）：
bash scripts/envcheck.sh --topo
```

## 编译命令

```shell
make
```

`make` 默认编译全部测试套（等价于 `make ubs`）。

编译成功后，可执行文件输出至 `bin/` 目录下。

## 编译说明

- `make` / `make ubs`：编译全部测试套，含原版 lmbench 与 UBS 扩展（需已安装 ubs-mem SDK）
- `make origin`：仅编译原版 lmbench 测试套（不含 UBS 扩展，无需 ubs-mem SDK）
- `make clean`：清理编译产物（含 `bin/` 下的可执行文件与目标文件）

编译 `ubs` 目标时，Makefile 自动探测已安装的 ubs-mem SDK 头文件位置，无需手工指定路径：

1. 优先执行 `rpm -ql ubs-mem-shmem` 定位 `ubs_mem_def.h` 所在目录（rpm 不可用或未装包时依次探测 `/usr/include/ubs_mem`、`/usr/include`、`/usr/local/ubs_mem/include`）
2. 新版布局（头文件在 `/usr/include` 下）：仅追加 `-I<头文件目录>` 与 `-lubsm_sdk`，库位于 `/usr/lib64` 默认搜索路径，无需 `-L`/`-rpath`
3. 旧版布局（头文件在 `/usr/local/ubs_mem/include`）：追加 `-I/usr/local/ubs_mem/include`、`-L/usr/local/ubs_mem/lib` 与 `-Wl,-rpath=/usr/local/ubs_mem/lib`
4. 未找到 SDK 时构建报错终止，提示先安装 `ubs-mem-shmem` 包

## 常见编译问题

| 问题 | 解决方法 |
|------|---------|
| 找不到 `rpc/rpc.h` 等头文件 | `yum install libtirpc-devel` |
| aarch64 上编译时打印 `unable to guess system type` | lmbench 自带的 gnu-os 脚本（2004 版 config.guess）未收录 aarch64 所致，不影响编译结果，产物位于 `bin/<os>/` |

## VS Code 转到定义（Ctrl+单击）

ublmbench 源码在 `src/`，还依赖 `libtirpc` 与 ubs-mem SDK 头文件。VS Code 默认找不到定义，Ctrl+单击不会跳转。

1. 用「打开文件夹」打开 **ublmbench 仓库根目录**（包含 `src/`、`Makefile`、`README.md` 的那一层）。
2. 安装扩展 [C/C++](https://marketplace.visualstudio.com/items?itemName=ms-vscode.cpptools)（`ms-vscode.cpptools`）。不要同时启用 Clangd，两个语言服务会抢「转到定义」。
3. 状态栏选择配置 `linux-aarch64` 或 `linux-x64`，然后 `Ctrl+Shift+P` → `Developer: Reload Window`。
4. 如果 Ctrl+单击变成了多光标，把 `editor.multiCursorModifier` 设为 `alt`（仓库 `.vscode/settings.json` 已设置）。
5. 更准确的跳转（可选，含 SDK 头文件）需要生成编译数据库：

```shell
chmod +x scripts/setup-vscode-intellisense.sh
./scripts/setup-vscode-intellisense.sh
```

然后 `Ctrl+Shift+P` → `C/C++: Reset IntelliSense Database`。仓库已提交 `.vscode` 配置，即使未安装 ubs-mem SDK，工程内部符号也可以跳转。跳转到 `ubs_mem.h` 等 SDK 头文件仍需安装 `ubs-mem-shmem` 与 `libtirpc-devel`。

# 四、使用方法

可执行文件在 `bin/` 下。aarch64 上 lmbench 的 `OS` 经常探测失败，产物会直接落在 `bin/bw_mem_ub`（路径里出现 `bin//` 也是这个原因）；探测成功时则在 `bin/<os>/`（例如 `bin/aarch64-linux-gnu/`）。

```shell
make
# 看实际落点
find bin -name bw_mem_ub
# 直接跑（OS 为空时）
./bin/bw_mem_ub
# 或把目录加进 PATH
export PATH="$(dirname "$(find "$PWD/bin" -name bw_mem_ub | head -n 1)"):$PATH"
bw_mem_ub
```

共享内存推荐用 `-H <内存提供方 hostname>`，**不必**先建共享域。借用内存可不指定 `-T/-k/-u/-p`，由 UBSE 选借出方；手动指定时四个参数必须一起给。hostname / slot / socket / port 以拓扑为准：

```shell
sudo -u ubse ubsectl display topo -t cpu
```

下面命令里的 `node1`、`-T 2` 等请换成拓扑里的真实值。`-m` 是 UBSM flag（共享常用 `8` = import NC；借用常用 `0`/`32`/`64`），详见「参数说明」。

## 测试套

### 1、带宽基准测试（bw_mem_ub）

- **命令**
  ```shell
  bw_mem_ub -P <并发数> -N <重复次数> -W <预热时间> -s <共享内存> -m <内存flag> -T <内存提供节点> -H <hostname> -k <socket> -u <numa> -p <port> <访存范围> <测试操作>
  ```
- **示例**
  ```shell
  # 共享内存（通过 -H 指定内存提供方，无需预先创建共享域）
  bw_mem_ub -P 2 -N 5 -W 3 -s -m 8 -H node1 128M rd
  # 共享内存（通过 -T 指定内存提供方，需预先创建共享域，见「共享域管理工具」一节）
  bw_mem_ub -P 2 -N 5 -W 3 -s -m 8 -T 1 128M rd
  # 借用内存
  bw_mem_ub -P 2 -N 5 -W 3 -m 32 -T 2 -k 0 -u 0 -p 1 128M rd
  ```

### 2、读写带宽基准测试—访存粒度64B（bw_mem_ub_64B）

- **命令**
  ```shell
  bw_mem_ub_64B -P <并发数> -N <重复次数> -W <预热时间> -s <共享内存> -m <内存flag> -T <内存提供节点> -H <hostname> -k <socket> -u <numa> -p <port> <访存范围> <测试操作>
  ```
- **示例**
  ```shell
  bw_mem_ub_64B -P 1 -N 5 -W 3 -s -m 8 -H node1 128M rd
  ```

### 3、读时延基准测试—指针追逐（lat_mem_rd_ub）

- **命令**
  ```shell
  lat_mem_rd_ub -P <并发数> -N <重复次数> -W <预热时间> -s <共享内存> -m <内存flag> -T <内存提供节点> -H <hostname> -k <socket> -u <numa> -p <port> -g <访问粒度> -t <随机访问> -J <跳过> <访存范围> <stride步长>
  ```
- **示例**
  ```shell
  lat_mem_rd_ub -P 1 -N 5 -W 3 -s -m 8 -H node1 -g 8 -t 128M
  ```

### 4、读时延基准测试—内存块遍历读时间，默认粒度64B（traverse_lat_rd_ub_64B）

- **命令**
  ```shell
  traverse_lat_rd_ub_64B -P <并发数> -N <重复次数> -W <预热时间> -s <共享内存> -m <内存flag> -T <内存提供节点> -H <hostname> -k <socket> -u <numa> -p <port> <访存范围> rd
  ```
- **示例**
  ```shell
  traverse_lat_rd_ub_64B -P 1 -N 5 -W 3 -s -m 8 -H node1 128M rd
  ```

### 5、写时延基准测试—共享内存pingpong遍历写时间，粒度64B（lat_mem_wr_ub_shm_64B）

- **命令**
  ```shell
  lat_mem_wr_ub_shm_64B -c <client模式> -N <重复次数> -s <共享内存> -m <内存flag> -T <共享内存分配节点> -H <hostname> -k <socket> -u <numa> -p <port> <访存范围>
  ```
- **示例**
  ```shell
  # 先在 server 端运行
  lat_mem_wr_ub_shm_64B -N 5 -s -m 8 -H node1 16k
  # 然后 client 端运行
  lat_mem_wr_ub_shm_64B -c -N 5 -s -m 8 -H node1 16k
  ```
  > server 端和 client 端的 `-N`、`-H` 参数以及访存范围应保持一致

## Demo

### 6、共享内存有效性测试（ub_mem_demo）

- **命令**
  ```shell
  ub_mem_demo -c <client模式> -s <共享内存> -m <内存flag> -T <共享内存分配节点> -H <hostname> -k <socket> -u <numa> -p <port> -d <写入内容> <访存范围>
  ```
- **示例**
  ```shell
  # 先在 server 端运行
  ub_mem_demo -s -m 0 -H node1 -d 123ABC 16k
  # 然后 client 端运行
  ub_mem_demo -c -s -m 2 -H node1 16k
  ```
  > server 端和 client 端的 `-H` 参数和访存范围应保持一致，server 若不指定 `-d` 则默认写入 `0x55AA`，client 无需 `-d` 参数

## 工具

### 7、共享域管理工具（ub_shm_region_ctl）

共享内存测试推荐通过 `-H <hostname>` 指定内存提供方，此时**无需任何前提准备**。***仅当通过 `-T <x>` 指定共享内存提供方时，才需预先创建好名为 `affinity_{x}` 的共享域***（`{x}` 即 UB_lmbench 工具的 `-T` 参数值）。`-T` 模式依赖共享域定位提供方节点，而 `-H` 模式直接通过 hostname 定位，因此不依赖共享域。

`ub_shm_region_ctl` 用于创建、查询和删除共享域，其配置文件 `cluster.conf`（位于仓库根目录）的编写示例如下：
![cluster.conf配置示例](doc/images/cluster_conf_example.png)

- **创建共享域**：编辑 `cluster.conf`，使共享域 `affinity_{x}` 下 affinity 的值为 `{x}`，然后执行 `ub_shm_region_ctl create -c cluster.conf`。之后运行 UB_lmbench 时，若 `-T x`，则会在第 x 个 hostname 的节点处创建共享内存。
- **查询共享域**：`ub_shm_region_ctl show -n <region_name>`。注意：UBSM 不提供枚举所有已创建共享域的接口，请按名称逐一查询。
- **删除共享域**：`ub_shm_region_ctl delete -c cluster.conf`。

## 参数说明

### 通用参数

| 参数 | 说明 |
|------|------|
| `-P` | 指定并发数，会创建 P 个子进程同时进行测试，每个进程会各自申请一份借用/共享内存 |
| `-N` | 指定测试重复次数，每个子进程会重复测试 N 遍以减小偶然误差。默认对结果取中位数，`lat_mem_rd_ub` 取最小值，`lat_mem_wr_ub_shm_64B` 取平均值 |
| `-W` | 指定预热时间，单位 μs，默认为 0 |
| `-m` | 指定内存的访问模式（flag），UBSM 接口的 flag 总结如下：<br>![UBSM接口flag总结](doc/images/ubsm_flag_summary.png) |

### 内存定位参数

| 参数 | 说明 |
|------|------|
| `-H` | 测试共享内存时，指定提供内存的 hostname，`-k`、`-u`、`-p` 可选，未指定时由 UBSE 自动选择。**推荐优先使用此方式**，无需预先创建共享域 |
| `-T` | 指定提供内存的节点。共享内存时 `-T` 不可与 `-k`、`-u`、`-p` 一同指定，且需预先创建名为 `affinity_{x}` 的共享域（见「共享域管理工具」一节）；借用内存时 `-T` 为目标 slot 且可省略，若省略则由 UBSE 自动选择节点，若指定则必须与 `-k`、`-u`、`-p` 一同指定 |
| `-k` | 指定提供内存的 target socket，取值 0 或 1。借用内存时必须与 `-T` 一同指定；共享内存时可选，与 `-H` 搭配使用 |
| `-u` | 指定提供内存的 target numa，必须处于目标 socket 下。借用内存时必须与 `-T` 一同指定；共享内存时可选，与 `-H` 搭配使用 |
| `-p` | 指定提供内存的 target port，需参考拓扑进行指定。借用内存时必须与 `-T` 一同指定；共享内存时可选，与 `-H` 搭配使用，但必须同时指定 `-k`、`-u` 中的至少一个 |

**远端内存申请参数组合：**

- 借用内存
  - **模式一（自动选择）**：`-T`、`-k`、`-u`、`-p` 均不指定，由 UBSE 内部算法自动选择借出方
  - **模式二（手动指定）**：`-T`、`-k`、`-u`、`-p` 均指定，即手动选择借出方
- 共享内存
  - **模式一（推荐）**：指定 `-H target_hostname`，`-k`、`-u`、`-p` 可按需指定（未指定时由 UBSE 自动选择；指定 `-p` 时须同时指定 `-k` 或 `-u`）
  - **模式二**：指定 `-T target_node`（需预先创建名为 `affinity_{x}` 的共享域，见「共享域管理工具」一节）

### 指针追逐专用参数

| 参数 | 说明 |
|------|------|
| `-g` | 指定指针追逐单次访问内存的大小，单位为字节。默认为 8（64 位系统中一个指针的大小），支持 8、16、32、64、128、256 |
| `-J` | 在指针追逐中跳过前面不同大小内存的测试，直接测试指定大小的内存 |

### 位置参数

| 参数 | 说明 |
|------|------|
| `size`（访存范围） | 必须带有单位，允许的单位有 B、K、k、M、m、G、g，不可小于 512B。`traverse_lat_rd_ub_64B` 也可使用 16B、32B、64B、128B、256B |
| `stride`（步长） | 单位为字节。当 `-g` 粒度小于 64 时 stride 默认为 64，当粒度大于 64 时 stride 默认与粒度相同。可以指定多个，若指定多个则会轮流对指定的步长分别进行测试。建议大于等于 `-g` 粒度值以避免测量结果偏小 |

## 注意事项

- 借用内存、CC 模式下的共享内存无法使用 LD64B、ST64B 指令，因此会自动使用 ld1、st1 等指令替代
- `bw_mem_ub`、`bw_mem_ub_64B` 在编译时使用 `-O2` 优化，`traverse_lat_rd_ub_64B` 使用 `-O0` 禁止优化

# 五、测试原理

## 带宽基准测试（bw_mem_ub）

根据指定的内存大小，准备相应的内存空间，然后以int数组的形式遍历访问。

- rd、wr与rdwr
  - 每16个字节中访问4个字节（即每访问1个int，跳过后面3个int） <img src="doc/images/bw_mem_ub_rdwr_pattern.png" width="1000" />
- frd与fwr
  - 以4B的粒度遍历整个数组 <img src="doc/images/bw_mem_ub_frd_fwr_pattern.png" width="1000" />

计算公式： 带宽 = 内存大小 \* 进程数目 / 访问耗时

**相对于原lmbench的改动点：**

- 内存分配接口修改为UB借用/共享内存接口；
- 添加rdwr21，测试读写比2:1时的带宽；

## 读写带宽基准测试—访存粒度64B（bw_mem_ub_64B）

根据指定的内存大小，准备相应的内存空间，然后以64B的粒度遍历访问。

- rd、wr与rdwr
  - 在带宽基准测试的基础上优化，每次访问内存均为64个字节，其中读测试使用LD64B命令，写测试使用ST64B命令
  - 每256个字节中访问64个字节。
  <img src="doc/images/bw_mem_ub_64B_rd_pattern.png" width="1000" />
   <img src="doc/images/bw_mem_ub_64B_wr_pattern.png" width="1000" />
- frd、fwr与frdwr
  - 以64B的粒度遍历整个数组
  <img src="doc/images/bw_mem_ub_64B_frd_pattern.png" width="1000" />
  <img src="doc/images/bw_mem_ub_64B_fwr_pattern.png" width="1000" />

计算公式： 带宽 = 内存大小 \* 进程数目 / 访问耗时

**相对于原lmbench的改动点：**

- 内存分配接口修改为UB借用/共享内存接口；
- 单次访问（读/写）粒度从4B变成64B，读使用指令LD64B，写使用指令ST64B；

## 读时延基准测试—指针追逐（lat_mem_rd_ub）

沿用lmbench指针追逐的机制，测量单次读取内存的时延，单位为纳秒，由于64位系统中指针大小为64bit，因此该测试默认粒度为8B。

1. 预先分配一个大型数组，数组中的每个元素都是一个指针，两两之间间隔stride个字节，stride默认为64；
2. 当不指定-t参数时，每个指针会指向数组中相近的下一个元素，如下图所示；
3. 测试代码从数组的第一个元素开始，按照指针的指向依次访问每个节点。每次访问都需要从内存中读取下一个节点的地址，然后才能继续访问；这样，每次访问都依赖于前一次访问的结果，形成了严格的串行操作；
4. 通过多次迭代地访问指针，并计算总时间，然后除以访问次数，得到平均每次访问指针的时延。 <img src="doc/images/lat_mem_rd_chase_sequential.png" width="1000" />
   当指定-t参数时，这些指针会被安排成一种随机顺序，使得每次内存访问都无法被硬件预取器预测，并最大化TLB未命中率； <img src="doc/images/lat_mem_rd_chase_random.png" width="1000" />

**相对于原lmbench的改动点：**

- 内存分配接口修改为UB借用/共享内存接口；
- 添加16B、32B、64B、128B、256B访问粒度，默认stride为max(64, 粒度)；

## 读时延基准测试—内存块遍历读时间，默认粒度64B（traverse_lat_rd_ub_64B）

当 内存大小大于或等于64B 时，测试原理与带宽测试（64B）类似，根据指定的内存大小，准备相应的内存空间，然后以64B的粒度遍历访问；

- rd
  - 每次访问内存均为64个字节，其中读测试使用LD64B指令，输出结果为遍历指定大小的内存所耗费的总时间。
  <img src="doc/images/traverse_lat_rd_ub_64B_pattern.png" width="1000" />

当内存大小为 16B 或 32B 时：由于大小不满足单个粒度的要求，分别使用ld1、ld2指令访问，粒度即 16B、32B。
当内存大小小于512B时，程序使用自行打点的方式进行计时，而不再使用lmbench框架。

**相对于原lmbench的改动点：**

- lmbench无该测试套，新增该测试套以用于评估遍历访问不同大小内存块的时间；

## 写时延基准测试——共享内存pingpong遍历写时间，粒度64B

根据指定的内存大小，准备相应的内存空间，以64B的粒度写共享内存，另一节点读取共享内存并校验，校验成功回送1个4B的reponse。

1. 需要在2个节点上启动程序，服务端负责创建共享内存并读取，客户端负责写入并统计时间；
2. 服务端创建共享内存，服务端和客户端均映射该共享内存，记该指针为target_shm；
3. 客户端开始测试过程，将共享内存清零，启动计时，以ST64B指令写满内存块，写入的内容若以4B的粒度读取则为1、0、0、0循环；
4. 然后向共享内存的起始位置target_shm写入4B的write_flag（-1）；
5. 服务端轮询target_shm，检测到写入-1后以LD64B或ld4指令读取内存块并以4B的粒度求和校验；
6. 服务端根据校验结果向target_shm写入4B的response，成功为1，错误则为0；
7. 客户端轮询target_shm，检测到写入后结束计时，并将该段计时累加进总耗时中；
8. 若校验结果正确，则会进入下一轮测试，否则服务端和客户端会终止测试流程；
9. 测试结束，客户端输出平均RTT为总耗时除以迭代次数；
<img src="doc/images/lat_mem_wr_ub_shm_64B_pingpong_flow.png" width="800" />

**相对于原lmbench的改动点：**

- lmbench无该测试套，共享内存写时延需要通过pingpong机制评测（校验共享内存写入成功），所以新增该测试套；

# 六、FAQ

## 参数与结果相关

**Q：如何知道借用内存的 `-T` 对应哪台机器？**

查看拓扑：
```shell
sudo -u ubse ubsectl display topo -t cpu
```
hostname 后面的数字即对应 `-T` 参数。

**Q：借用内存的 `-T`、`-k`、`-u`、`-p`，共享内存的 `-H`、`-k`、`-u`、`-p` 参数如何设定？**

与上一问题类似，查看拓扑：
```shell
sudo -u ubse ubsectl display topo -t cpu
```
拓扑信息的每一行中，显示了 node（包括 hostname 和 slot id）、socket、port 的对应关系，由此进行设定。`-u` 随意设置，只要满足指定的 numa 处于指定的 socket 上即可。

**Q：指针追逐测试结果出现两列是什么含义？**

lmbench 在测试指针追逐时，会将内存从较小的初始值逐渐增大至指定大小，并分别测试各自的读时延，因此结果的左边一列表示内存大小（MB），右边一列表示时延（ns）。

在内存较小时，测出的读时延对应 L1 缓存，随着内存增大，时延又分别对应 L2、L3、真实内存时延。若只想获取指定大小内存的读时延，可以添加 `-J` 参数，以跳过前面不同大小内存的测试。


## 运行问题

> 提示：大多数问题都是环境问题。先在本机跑 `bash scripts/envcheck.sh`（需要拓扑时加 `--topo`），再核对参数（比如 `-H` 的 hostname 是否打错）。用同样的工具换一个环境跑，如果能跑通，则能够证实环境问题。

**Q：创建共享内存报错 Error 6050**

可能是已经存在了名称相同的共享内存，请通过下文的常用指令查看已存在的共享内存，确认存在同名的之后可以考虑删掉旧的。对于 pingpong，也可以通过 `-n` 参数设置别的内存名称后缀。

**Q：创建共享内存报错 6020**

如果是通过 `-T` 参数测试共享内存，一个可能的原因是共享域不存在，创建一下共享域试试。

**Q：pingpong 测试中创建和释放共享内存报错**

这是因为 client 和 server 在测试操作前后分别都会执行创建和释放共享内存的操作，而共享内存有一方已经创建/释放了，另一方再执行相应操作就会报错，这属于正常运行情况，不是错误。

**Q：程序报 bus error，然后不出结果**

可能是因为 LD64B、ST64B 指令不支持 CC 和本地内存，先检查参数是否有问题。如果运行的是 `bw_mem_ub_64B`，则可以用相同的参数运行 `bw_mem_ub`，如果运行成功了，则说明确实是 CC 模式问题，否则应该是环境问题。

**Q：程序直接结束，然后不出结果**

同上，检查是否为 CC 模式下使用了不支持的指令。

**Q：pingpong 卡着不动**

可能是没开 snoop。

## 共享内存相关常用指令

```shell
# 查看拓扑
sudo -u ubse ubsectl display topo -t cpu

# 查看借用详情
sudo -u ubse ubsectl display memory -t borrow_detail

# 查看共享内存信息
sudo -u ubse ubsectl display memory -t borrow_detail

# 删除共享内存
/home/bin/shm_mem_delete lm_bench0674

# 一键全清 lmbench 相关共享内存
sudo -u ubse ubsectl display memory -t borrow_detail | grep lmbench | awk '{print $1}' | xargs -I {} /home/bin/shm_mem_delete {}

# 创建共享域（先修改好 cluster.conf）
ub_shm_region_ctl create -c cluster.conf
```

# 七、参考链接

- [ClusterBench 通算超节点测试套件](https://atomgit.com/benchmark-sig/ClusterBench)
- [lmbench 官方文档](https://lmbench.sourceforge.net/)
- [UBSM 接口说明](https://atomgit.com/openeuler/ubs-mem/blob/master/docs/zh/api_description.md)
- [UBSE CLI 使用指南](https://atomgit.com/openeuler/ubs-engine/blob/master/docs/zh/ubse/ubse_cli_user_guide.md)
