# DNS Relay Server - 计算机网络课程设计

## 项目简介

实现一个 DNS 中继服务器程序，根据本地域名表 `dnsrelay.txt` 进行：
- **拦截**: 域名对应 `0.0.0.0` 时返回 NXDOMAIN（域名不存在）
- **中继应答**: 域名对应真实 IP 时直接返回该 IP
- **转发**: 域名不在表中时转发给上游 DNS 服务器并返回结果

## 编译

需要 MinGW (gcc) 环境：

```bash
make
```

或直接使用 gcc：

```bash
gcc -Wall -O2 -o dnsrelay.exe dnsrelay.c -lws2_32
```

## 使用方法

```
dnsrelay [-d | -dd] [<dns-server>] [<db-file>]
```

### 参数说明

| 参数 | 说明 | 默认值 |
|------|------|--------|
| `-d` | 调试级别1，显示查询摘要 | 不启用 |
| `-dd` | 调试级别2，显示详细收发信息 | 不启用 |
| `<dns-server>` | 上游 DNS 服务器 IP 地址 | `202.106.0.20` |
| `<db-file>` | 中继表文件路径 | `dnsrelay.txt` |

### 运行示例

```bash
# 默认模式运行
dnsrelay

# 调试模式，使用 Google DNS 作为上游
dnsrelay -d 8.8.8.8

# 详细调试，指定上游DNS和数据库文件
dnsrelay -dd 8.8.8.8 dnsrelay.txt

# 以管理员权限运行（绑定53端口需要管理员权限）
# 右键以管理员身份运行 cmd，然后执行：
dnsrelay -d 114.114.114.114 ../dnsrelay.txt
```

> **注意**: UDP 53 端口是 DNS 服务的标准端口，Windows 下绑定此端口需要**管理员权限**。

## 验证方法

使用 `nslookup` 工具验证：

```bash
# 1. 测试中继表中的域名（应返回表中配置的 IP）
nslookup sina 127.0.0.1
# 预期结果: 202.108.33.89

nslookup bupt 127.0.0.1
# 预期结果: 123.127.134.10

# 2. 测试被拦截的域名（应返回 NXDOMAIN）
nslookup 008.cn 127.0.0.1
# 预期结果: DNS request timed out / Non-existent domain

# 3. 测试不在表中的域名（应转发给上游 DNS 并返回真实结果）
nslookup www.baidu.com 127.0.0.1
# 预期结果: 返回百度的真实 IP 地址
```

## 中继表格式 (`dnsrelay.txt`)

每行格式: `<IP地址> <域名>`

```
0.0.0.0          ad.example.com    # 拦截：返回 NXDOMAIN
202.108.33.89    sina              # 中继：返回指定 IP
123.127.134.10   bupt              # 中继：返回指定 IP
```

## 技术要点

- 基于 RFC 1035 实现 DNS 报文解析和构造
- 支持 DNS 压缩指针解析
- 域名匹配大小写不敏感
- 使用哈希表存储中继记录，查询效率 O(1)
- 使用 UDP socket 进行 DNS 通信
- 使用 `select()` 同时监听客户端和上游 DNS 的响应
