/*
 * dnsrelay.c - DNS 中继服务器
 *
 * 计算机网络课程设计
 * 实现一个 DNS 中继服务器，根据本地域名表进行拦截、应答或转发
 *
 * 用法: dnsrelay [-d | -dd] [<dns-server>] [<db-file>]
 *
 * 编译 (MSVC):  cl /utf-8 /W4 /O2 /Fe:dnsrelay.exe dnsrelay.c ws2_32.lib /link
 * 编译 (MinGW): gcc -Wall -O2 -o dnsrelay.exe dnsrelay.c -lws2_32
 */

#define _CRT_SECURE_NO_WARNINGS
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <time.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#pragma comment(lib, "ws2_32.lib")
#include <windows.h>

/* ======================== 常量定义 ======================== */

#define DNS_PORT        53          /* DNS 服务端口 */
#define DNS_BUF_SIZE    512         /* UDP DNS 报文最大长度 */
#define MAX_DOMAIN_LEN  256         /* 域名最大长度 */
#define TABLE_SIZE      1024        /* 哈希表大小 */
#define UPSTREAM_PORT   53          /* 上游 DNS 端口 */
#define RECV_TIMEOUT    5000        /* 上游 DNS 超时时间(ms) */

/* DNS 报文标志位 */
#define DNS_QR_RESPONSE 0x8000      /* QR = 1: 响应 */
#define DNS_AA          0x0400      /* AA: 权威应答 */
#define DNS_RD          0x0100      /* RD: 期望递归 */
#define DNS_RA          0x0080      /* RA: 可用递归 */
#define DNS_RCODE_OK    0x0000      /* RCODE = 0: 无错误 */
#define DNS_RCODE_NXDOMAIN 0x0003   /* RCODE = 3: 域名不存在 */

/* DNS 记录类型 */
#define DNS_TYPE_A      1           /* A 记录: IPv4 地址 */
#define DNS_TYPE_NS     2           /* NS 记录: 域名服务器 */
#define DNS_TYPE_CNAME  5           /* CNAME 记录: 别名 */
#define DNS_TYPE_SOA    6           /* SOA 记录: 起始授权 */
#define DNS_TYPE_PTR    12          /* PTR 记录: 指针 */
#define DNS_TYPE_MX     15          /* MX 记录: 邮件交换 */
#define DNS_CLASS_IN    1           /* CLASS IN: Internet */

/* ======================== 数据结构 ======================== */

/* DNS 报文头 (固定 12 字节) */
#pragma pack(push, 1)
typedef struct {
    unsigned short id;          /* 标识符: 用于匹配请求和响应 */
    unsigned short flags;       /* 标志: QR|Opcode|AA|TC|RD|RA|Z|RCODE */
    unsigned short qdcount;     /* 问题数 */
    unsigned short ancount;     /* 回答数 */
    unsigned short nscount;     /* 权威数 */
    unsigned short arcount;     /* 附加数 */
} DNSHeader;
#pragma pack(pop)

/* 中继表节点 (哈希链表) */
typedef struct RelayEntry {
    char domain[MAX_DOMAIN_LEN];    /* 域名 (小写存储) */
    struct in_addr ip;              /* IP 地址 */
    struct RelayEntry *next;        /* 链表下一个节点 */
} RelayEntry;

/* 待转发查询的上下文信息 */
typedef struct {
    unsigned short orig_id;             /* 原始查询 ID (客户端发来的) */
    unsigned short new_id;              /* 转发时生成的新 ID */
    struct sockaddr_in client_addr;     /* 客户端地址 */
    int client_addr_len;                /* 地址长度 */
} PendingQuery;

/* ======================== 全局变量 ======================== */

static RelayEntry *relay_table[TABLE_SIZE];    /* 中继哈希表 */
static int debug_level = 0;                     /* 调试级别: 0=关闭, 1=基本, 2=详细 */
static struct in_addr upstream_dns;             /* 上游 DNS 服务器地址 */
static char db_file[MAX_DOMAIN_LEN] = "dnsrelay.txt"; /* 中继表文件路径 */

/* ======================== 哈希函数 ======================== */

/*
 * DJB2 哈希算法
 * 对域名进行大小写不敏感的哈希计算
 */
static unsigned int hash_domain(const char *domain) {
    unsigned int hash = 5381;
    while (*domain) {
        hash = ((hash << 5) + hash) + tolower((unsigned char)*domain);
        domain++;
    }
    return hash % TABLE_SIZE;
}

/* ======================== 中继表管理 ======================== */

/* 将字符串转换为小写 */
static void to_lower(char *str) {
    while (*str) {
        *str = (char)tolower((unsigned char)*str);
        str++;
    }
}

/*
 * 加载中继表文件
 * 文件格式: 每行一个 "IP地址 域名" 对
 *   - IP 为 0.0.0.0 表示拦截该域名
 *   - IP 为真实地址表示直接返回该地址
 * 返回: 加载的记录数，失败返回 -1
 */
static int load_relay_table(const char *filename) {
    FILE *fp;
    char line[512];
    char ip_str[64];
    char domain[MAX_DOMAIN_LEN];
    int count = 0;

    fp = fopen(filename, "r");
    if (!fp) {
        fprintf(stderr, "**** 无法打开数据库文件: %s\n", filename);
        return -1;
    }

    while (fgets(line, sizeof(line), fp)) {
        /* 去掉行尾换行符 */
        line[strcspn(line, "\r\n")] = '\0';

        /* 跳过空行 */
        if (strlen(line) == 0) continue;

        /* 解析: IP地址 域名 */
        if (sscanf(line, "%63s %255s", ip_str, domain) != 2) continue;

        /* 域名统一转为小写存储 */
        to_lower(domain);

        /* 创建新节点 */
        RelayEntry *entry = (RelayEntry *)malloc(sizeof(RelayEntry));
        if (!entry) {
            fprintf(stderr, "**** 内存分配失败\n");
            continue;
        }

        strncpy(entry->domain, domain, MAX_DOMAIN_LEN - 1);
        entry->domain[MAX_DOMAIN_LEN - 1] = '\0';
        inet_pton(AF_INET, ip_str, &entry->ip);

        /* 插入哈希表 (头插法) */
        unsigned int idx = hash_domain(domain);
        entry->next = relay_table[idx];
        relay_table[idx] = entry;
        count++;
    }

    fclose(fp);

    if (debug_level >= 1) {
        printf("已加载 %d 条中继记录 (来自 %s)\n", count, filename);
    }

    return count;
}

/*
 * 在中继表中查找域名
 * 返回: IP 地址指针，未找到返回 NULL
 */
static struct in_addr *lookup_relay(const char *domain) {
    char lower_domain[MAX_DOMAIN_LEN];
    strncpy(lower_domain, domain, MAX_DOMAIN_LEN - 1);
    lower_domain[MAX_DOMAIN_LEN - 1] = '\0';
    to_lower(lower_domain);

    unsigned int idx = hash_domain(lower_domain);
    RelayEntry *entry = relay_table[idx];

    while (entry) {
        if (strcmp(entry->domain, lower_domain) == 0) {
            return &entry->ip;
        }
        entry = entry->next;
    }
    return NULL;
}

/* 释放中继表内存 */
static void free_relay_table(void) {
    int i;
    for (i = 0; i < TABLE_SIZE; i++) {
        RelayEntry *entry = relay_table[i];
        while (entry) {
            RelayEntry *next = entry->next;
            free(entry);
            entry = next;
        }
        relay_table[i] = NULL;
    }
}

/* ======================== DNS 报文解析 ======================== */

/*
 * 从 DNS 报文中解析域名 (QNAME)
 * 支持标签序列和压缩指针 (RFC 1035 §4.1.4)
 *
 * 参数:
 *   buf    - 报文缓冲区起始位置
 *   offset - 域名在报文中的起始偏移
 *   domain - 输出的域名字符串缓冲区
 * 返回: 域名字段占用的字节数
 */
static int parse_domain_name(const unsigned char *buf, int offset, char *domain) {
    int i = offset;
    int j = 0;
    int jumped = 0;         /* 是否已跳转到压缩指针 */
    int ret_offset = 0;     /* 压缩指针后的返回偏移 */

    while (buf[i] != 0) {
        /* 检查是否为压缩指针 (高2位为 11) */
        if ((buf[i] & 0xC0) == 0xC0) {
            if (!jumped) {
                ret_offset = i + 2;  /* 指针占2字节，记录返回偏移 */
            }
            /* 解析14位偏移量 */
            i = ((buf[i] & 0x3F) << 8) | buf[i + 1];
            jumped = 1;
            continue;
        }

        /* 普通标签: 长度字节 + 标签内容 */
        int label_len = buf[i];
        i++;

        /* 在标签之间添加点号分隔符 */
        if (j > 0 && j < MAX_DOMAIN_LEN - 1) {
            domain[j++] = '.';
        }

        /* 复制标签内容 */
        int k;
        for (k = 0; k < label_len && j < MAX_DOMAIN_LEN - 1; k++) {
            domain[j++] = buf[i + k];
        }
        i += label_len;
    }

    domain[j] = '\0';

    if (jumped) {
        return ret_offset - offset;
    }
    return (i + 1) - offset;  /* +1 跳过终止的 0 字节 */
}

/*
 * 从 DNS 查询报文中提取查询的域名
 * 返回: 域名字段长度，失败返回 -1
 */
static int extract_query_domain(const unsigned char *buf, int buf_len, char *domain) {
    if (buf_len < 12) return -1;  /* 至少需要 Header 的 12 字节 */

    /* 域名从 Header 之后开始 (偏移 12) */
    return parse_domain_name(buf, 12, domain);
}

/* ======================== DNS 响应构造 ======================== */

/*
 * 构造 NXDOMAIN 响应 (域名不存在)
 * 基于原始查询报文修改标志位
 * 返回: 响应报文的总长度
 */
static int build_nxdomain_response(const unsigned char *query, int query_len,
                                    unsigned char *response) {
    /* 复制整个查询报文 */
    memcpy(response, query, query_len);

    /* 修改 Header 标志位 */
    DNSHeader *hdr = (DNSHeader *)response;
    hdr->flags = htons(
        DNS_QR_RESPONSE |       /* QR = 1: 这是一个响应 */
        DNS_RD |                /* 保留原 RD 位 */
        DNS_RA |                /* RA = 1: 支持递归 */
        DNS_RCODE_NXDOMAIN      /* RCODE = 3: 域名不存在 */
    );
    hdr->ancount = 0;           /* 无回答记录 */
    hdr->nscount = 0;
    hdr->arcount = 0;

    return query_len;
}

/*
 * 构造 A 记录响应
 * 基于原始查询报文，在查询之后追加 Answer RR
 * 返回: 响应报文的总长度
 */
static int build_a_response(const unsigned char *query, int query_len,
                             unsigned char *response, struct in_addr ip) {
    /* 复制查询报文 */
    memcpy(response, query, query_len);

    /* 修改 Header 标志位 */
    DNSHeader *hdr = (DNSHeader *)response;
    hdr->flags = htons(
        DNS_QR_RESPONSE |       /* QR = 1: 响应 */
        DNS_RD |
        DNS_RA |
        DNS_RCODE_OK            /* RCODE = 0: 成功 */
    );
    hdr->ancount = htons(1);    /* 1 个回答记录 */
    hdr->nscount = 0;
    hdr->arcount = 0;

    /* 追加 Answer RR */
    int pos = query_len;

    /* NAME: 使用压缩指针指向查询中的域名 (偏移 12) */
    response[pos++] = 0xC0;     /* 压缩指针高字节: 11000000 */
    response[pos++] = 0x0C;     /* 压缩指针低字节: 偏移 12 */

    /* TYPE: A 记录 (值为 1) */
    response[pos++] = 0x00;
    response[pos++] = DNS_TYPE_A;

    /* CLASS: IN (值为 1) */
    response[pos++] = 0x00;
    response[pos++] = DNS_CLASS_IN;

    /* TTL: 3600 秒 (1小时) */
    response[pos++] = 0x00;
    response[pos++] = 0x00;
    response[pos++] = 0x0E;
    response[pos++] = 0x10;

    /* RDLENGTH: 4 字节 (IPv4 地址长度) */
    response[pos++] = 0x00;
    response[pos++] = 0x04;

    /* RDATA: IPv4 地址 (网络字节序) */
    memcpy(response + pos, &ip, 4);
    pos += 4;

    return pos;
}

/* ======================== 调试输出 ======================== */

/* 打印 IP 地址 (调试级别 >= 2) */
static void debug_print_ip(const struct in_addr *ip, const char *prefix) {
    if (debug_level >= 2) {
        char ip_str[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, ip, ip_str, INET_ADDRSTRLEN);
        printf("  %s: %s\n", prefix, ip_str);
    }
}

/* 打印收发日志 (调试级别 >= 1) */
static void debug_print_sendrecv(const char *direction, const struct sockaddr_in *addr,
                                  unsigned short orig_id, unsigned short new_id) {
    if (debug_level >= 1) {
        char ip_str[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &addr->sin_addr, ip_str, INET_ADDRSTRLEN);
        int port = ntohs(addr->sin_port);

        if (orig_id != new_id) {
            printf("[ID %04x -> %04x] %s %s:%d\n", orig_id, new_id, direction, ip_str, port);
        } else {
            printf("[ID %04x] %s %s:%d\n", orig_id, direction, ip_str, port);
        }
    }
}

/* ======================== 命令行参数 ======================== */

static void print_usage(void) {
    printf("DNS Relay Server - 计算机网络课程设计\n");
    printf("用法: dnsrelay [-d | -dd] [<dns-server>] [<db-file>]\n");
    printf("  -d          调试级别1 (显示查询摘要)\n");
    printf("  -dd         调试级别2 (显示详细信息)\n");
    printf("  dns-server  上游DNS服务器IP (默认: 114.114.114.114)\n");
    printf("  db-file     中继表文件路径 (默认: dnsrelay.txt)\n");
}

/* 解析命令行参数 */
static int parse_args(int argc, char *argv[]) {
    int i;
    int server_set = 0;

    /* 设置默认上游 DNS 服务器 */
    inet_pton(AF_INET, "114.114.114.114", &upstream_dns);

    for (i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-d") == 0) {
            debug_level = 1;
        } else if (strcmp(argv[i], "-dd") == 0) {
            debug_level = 2;
        } else if (argv[i][0] != '-') {
            if (!server_set) {
                /* 第一个非选项参数: 上游 DNS 服务器地址 */
                if (inet_pton(AF_INET, argv[i], &upstream_dns) != 1) {
                    fprintf(stderr, "**** 无效的DNS服务器地址: %s\n", argv[i]);
                    return -1;
                }
                server_set = 1;
            } else {
                /* 第二个非选项参数: 数据库文件路径 */
                strncpy(db_file, argv[i], MAX_DOMAIN_LEN - 1);
                db_file[MAX_DOMAIN_LEN - 1] = '\0';
            }
        } else {
            fprintf(stderr, "**** 未知选项: %s\n", argv[i]);
            print_usage();
            return -1;
        }
    }

    return 0;
}

/* ======================== 待转发查询管理 ======================== */

static PendingQuery *pending = NULL;        /* 待转发查询数组 */
static int pending_size = 0;                /* 当前待转发查询数 */
static int pending_capacity = 0;            /* 数组容量 */

/* 添加一个待转发查询 */
static void add_pending(unsigned short orig_id, unsigned short new_id, struct sockaddr_in *client_addr) {
    if (pending_size >= pending_capacity) {
        pending_capacity = pending_capacity == 0 ? 64 : pending_capacity * 2;
        pending = (PendingQuery *)realloc(pending, sizeof(PendingQuery) * pending_capacity);
    }
    pending[pending_size].orig_id = orig_id;
    pending[pending_size].new_id = new_id;
    memcpy(&pending[pending_size].client_addr, client_addr, sizeof(struct sockaddr_in));
    pending[pending_size].client_addr_len = sizeof(struct sockaddr_in);
    pending_size++;
}

/* 根据新 ID 查找待转发查询 */
static PendingQuery *find_pending(unsigned short id) {
    int i;
    for (i = 0; i < pending_size; i++) {
        if (pending[i].new_id == id) {
            return &pending[i];
        }
    }
    return NULL;
}

/* 根据新 ID 移除一个待转发查询 */
static void remove_pending(unsigned short id) {
    int i;
    for (i = 0; i < pending_size; i++) {
        if (pending[i].new_id == id) {
            /* 用最后一个元素覆盖 */
            pending[i] = pending[pending_size - 1];
            pending_size--;
            return;
        }
    }
}

/* 生成随机查询 ID */
static unsigned short generate_id(void) {
    return (unsigned short)(rand() & 0xFFFF);
}

/* ======================== 主程序 ======================== */

int main(int argc, char *argv[]) {
    WSADATA wsa;
    SOCKET listen_sock, upstream_sock;
    struct sockaddr_in listen_addr, upstream_addr, client_addr;
    int client_addr_len;
    unsigned char recv_buf[DNS_BUF_SIZE];
    unsigned char send_buf[DNS_BUF_SIZE + 16]; /* 略大以容纳追加的 Answer RR */
    int recv_len, send_len;
    int ret;
    char domain[MAX_DOMAIN_LEN];

    /* 解析命令行参数 */
    if (parse_args(argc, argv) != 0) {
        return 1;
    }

    /* 设置控制台为 UTF-8 编码，解决中文乱码 */
    SetConsoleOutputCP(CP_UTF8);

    /* 初始化 Winsock */
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "**** WSAStartup 失败: %d\n", WSAGetLastError());
        return 1;
    }

    /* 初始化随机数种子 (用于生成转发 ID) */
    srand((unsigned int)time(NULL));

    /* 加载中继表 */
    ret = load_relay_table(db_file);
    if (ret < 0) {
        WSACleanup();
        return 1;
    }

    /* ========== 创建监听 socket ========== */

    listen_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (listen_sock == INVALID_SOCKET) {
        fprintf(stderr, "**** 创建socket失败: %d\n", WSAGetLastError());
        WSACleanup();
        return 1;
    }

    /* 绑定到 UDP 53 端口 (DNS 标准端口) */
    memset(&listen_addr, 0, sizeof(listen_addr));
    listen_addr.sin_family = AF_INET;
    listen_addr.sin_addr.s_addr = inet_addr("127.0.0.1");  /* 只监听本地回环 */
    listen_addr.sin_port = htons(DNS_PORT);

    if (bind(listen_sock, (struct sockaddr *)&listen_addr, sizeof(listen_addr)) == SOCKET_ERROR) {
        fprintf(stderr, "**** 绑定 UDP 端口 %d 失败, Error %d\n", DNS_PORT, WSAGetLastError());
        closesocket(listen_sock);
        WSACleanup();
        return 1;
    }

    printf("Bind UDP port %d ... OK!\n", DNS_PORT);
    printf("Debug level %d.\n", debug_level);

    /* 打印上游 DNS 服务器信息 */
    {
        char dns_str[INET_ADDRSTRLEN];
        inet_ntop(AF_INET, &upstream_dns, dns_str, INET_ADDRSTRLEN);
        printf("Name server %s:%d.\n", dns_str, UPSTREAM_PORT);
    }

    /* ========== 创建上游转发 socket ========== */

    upstream_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (upstream_sock == INVALID_SOCKET) {
        fprintf(stderr, "**** 创建上游socket失败: %d\n", WSAGetLastError());
        closesocket(listen_sock);
        WSACleanup();
        return 1;
    }

    /* 设置上游 DNS 服务器地址 */
    memset(&upstream_addr, 0, sizeof(upstream_addr));
    upstream_addr.sin_family = AF_INET;
    upstream_addr.sin_addr = upstream_dns;
    upstream_addr.sin_port = htons(UPSTREAM_PORT);

    /* 设置上游 socket 接收超时 */
    {
        int timeout = RECV_TIMEOUT;
        setsockopt(upstream_sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
    }

    printf("DNS Relay 服务已启动，等待查询...\n\n");

    /* ==================== 主循环 ==================== */
    while (1) {
        fd_set read_fds;
        struct timeval tv;
        SOCKET max_sock;

        /* 使用 select 同时监听客户端和上游 DNS 的响应 */
        FD_ZERO(&read_fds);
        FD_SET(listen_sock, &read_fds);     /* 监听客户端查询 */
        FD_SET(upstream_sock, &read_fds);   /* 监听上游响应 */
        max_sock = (listen_sock > upstream_sock) ? listen_sock : upstream_sock;

        tv.tv_sec = 1;      /* 超时 1 秒 */
        tv.tv_usec = 0;

        ret = select((int)(max_sock + 1), &read_fds, NULL, NULL, &tv);
        if (ret == SOCKET_ERROR) {
            fprintf(stderr, "**** select() 错误: %d\n", WSAGetLastError());
            break;
        }
        if (ret == 0) {
            if (pending_size > 0 && debug_level >= 2) {
                printf("  [select 超时, 仍有 %d 个待转发查询]\n", pending_size);
            }
            continue;  /* 超时，继续循环 */
        }
        if (debug_level >= 2) {
            printf("  [select 返回: listen=%d, upstream=%d]\n",
                   FD_ISSET(listen_sock, &read_fds), FD_ISSET(upstream_sock, &read_fds));
        }

        /* ---------- 处理来自客户端的 DNS 查询 ---------- */
        if (FD_ISSET(listen_sock, &read_fds)) {
            client_addr_len = sizeof(client_addr);
            recv_len = recvfrom(listen_sock, (char *)recv_buf, DNS_BUF_SIZE, 0,
                                (struct sockaddr *)&client_addr, &client_addr_len);

            if (recv_len == SOCKET_ERROR) {
                fprintf(stderr, "**** recvfrom() Error #%d\n", WSAGetLastError());
                continue;
            }

            if (recv_len < 12) continue;  /* 报文太短，不是有效 DNS 报文 */

            /* 解析 DNS Header */
            DNSHeader *hdr = (DNSHeader *)recv_buf;

            /* 只处理标准查询 (QR=0, Opcode=0) */
            unsigned short flags = ntohs(hdr->flags);
            if ((flags & 0x8000) != 0) continue;    /* 是响应报文，跳过 */
            if ((flags & 0x7800) != 0) continue;    /* 非标准查询，跳过 */

            unsigned short orig_id = ntohs(hdr->id);

            /* 解析查询域名 */
            if (extract_query_domain(recv_buf, recv_len, domain) < 0) {
                continue;
            }

            /* 调试: 打印收到的查询 */
            if (debug_level >= 1) {
                char client_ip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &client_addr.sin_addr, client_ip, INET_ADDRSTRLEN);
                printf("收到来自 %s:%d 的查询: %s (ID=%04x)\n",
                       client_ip, ntohs(client_addr.sin_port), domain, orig_id);
            }

            /* 在中继表中查找 */
            struct in_addr *found_ip = lookup_relay(domain);

            if (found_ip != NULL) {
                /* ===== 在表中找到了 ===== */

                if (found_ip->s_addr == 0) {
                    /* IP = 0.0.0.0: 拦截，返回 NXDOMAIN */
                    send_len = build_nxdomain_response(recv_buf, recv_len, send_buf);

                    if (debug_level >= 1) {
                        printf("  -> 拦截 (0.0.0.0), 返回 NXDOMAIN\n");
                    }

                    sendto(listen_sock, (char *)send_buf, send_len, 0,
                           (struct sockaddr *)&client_addr, client_addr_len);

                } else {
                    /* 有真实 IP: 直接返回 A 记录应答 */
                    send_len = build_a_response(recv_buf, recv_len, send_buf, *found_ip);

                    debug_print_ip(found_ip, "应答IP");

                    if (debug_level >= 1) {
                        char ip_str[INET_ADDRSTRLEN];
                        inet_ntop(AF_INET, found_ip, ip_str, INET_ADDRSTRLEN);
                        printf("  -> 命中中继表, 返回 %s\n", ip_str);
                    }

                    sendto(listen_sock, (char *)send_buf, send_len, 0,
                           (struct sockaddr *)&client_addr, client_addr_len);
                }
            } else {
                /* ===== 未找到: 转发给上游 DNS 服务器 ===== */

                /* 生成新的查询 ID (区分不同客户端请求) */
                unsigned short new_id = generate_id();
                hdr->id = htons(new_id);

                /* 保存原始 ID 和新 ID (上游回复时用新 ID 匹配) */
                add_pending(orig_id, new_id, &client_addr);

                if (debug_level >= 1) {
                    printf("  -> 转发给上游 DNS (ID: %04x -> %04x)\n", orig_id, new_id);
                }

                debug_print_sendrecv("SEND to", &upstream_addr, orig_id, new_id);

                /* 发送给上游 DNS 服务器 */
                ret = sendto(upstream_sock, (char *)recv_buf, recv_len, 0,
                             (struct sockaddr *)&upstream_addr, sizeof(upstream_addr));

                if (ret == SOCKET_ERROR) {
                    fprintf(stderr, "**** 转发给上游DNS失败, error %d\n", WSAGetLastError());
                    remove_pending(new_id);
                } else {
                    if (debug_level >= 2) {
                        printf("  -> send() 成功, 发送了 %d 字节\n", ret);
                    }
                }
            }
        }

        /* ---------- 处理来自上游 DNS 的响应 ---------- */
        if (FD_ISSET(upstream_sock, &read_fds)) {
            struct sockaddr_in from_addr;
            int from_addr_len = sizeof(from_addr);
            if (debug_level >= 2) printf("  -> upstream_sock 可读, 准备 recvfrom...\n");
            recv_len = recvfrom(upstream_sock, (char *)recv_buf, DNS_BUF_SIZE, 0,
                                (struct sockaddr *)&from_addr, &from_addr_len);

            if (recv_len == SOCKET_ERROR) {
                int err = WSAGetLastError();
                if (err == WSAETIMEDOUT) {
                    printf("  -> 上游 recv 超时 (WSAETIMEDOUT)\n");
                } else {
                    fprintf(stderr, "**** 上游 recv() Error #%d\n", err);
                }
                continue;
            }

            if (recv_len < 12) {
                printf("  -> 上游响应太短: %d 字节\n", recv_len);
                continue;
            }
            if (debug_level >= 2) printf("  -> recv() 成功, 收到 %d 字节\n", recv_len);

            /* 解析响应中的 ID */
            DNSHeader *resp_hdr = (DNSHeader *)recv_buf;
            unsigned short resp_id = ntohs(resp_hdr->id);

            /* 查找对应的待转发查询 */
            PendingQuery *pq = find_pending(resp_id);
            if (!pq) {
                if (debug_level >= 2) {
                    printf("  -> 收到未知ID=%04x的响应，丢弃\n", resp_id);
                }
                continue;
            }

            /* 恢复原始查询 ID (客户端认识的 ID) */
            resp_hdr->id = htons(pq->orig_id);

            /* 调试: 打印响应信息 */
            if (debug_level >= 1) {
                if (extract_query_domain(recv_buf, recv_len, domain) >= 0) {
                    unsigned short resp_flags = ntohs(resp_hdr->flags);
                    int rcode = resp_flags & 0x000F;
                    printf("  -> 上游响应: %s (RCODE=%d)\n", domain, rcode);
                }
            }

            debug_print_sendrecv("RECV from", &from_addr, pq->orig_id, resp_id);

            /* 调试: 详细信息仅在 -dd 模式显示 */
            if (debug_level >= 2) {
                char cip[INET_ADDRSTRLEN];
                inet_ntop(AF_INET, &pq->client_addr.sin_addr, cip, INET_ADDRSTRLEN);
                printf("  -> 转发给客户端 %s:%d, 报文长度=%d, ID=%04x\n",
                       cip, ntohs(pq->client_addr.sin_port), recv_len, pq->orig_id);
            }

            /* 调试: 打印回复报文前16字节的十六进制 */
            if (debug_level >= 2) {
                int dump_len = recv_len < 16 ? recv_len : 16;
                printf("  -> 回复报文(%d字节) HEX: ", recv_len);
                int di;
                for (di = 0; di < dump_len; di++) {
                    printf("%02x ", recv_buf[di]);
                }
                printf("\n");
                printf("  -> 客户端地址: %s:%d\n",
                       inet_ntoa(pq->client_addr.sin_addr),
                       ntohs(pq->client_addr.sin_port));
            }

            /* 将响应转发给原始客户端 */
            ret = sendto(listen_sock, (char *)recv_buf, recv_len, 0,
                         (struct sockaddr *)&pq->client_addr, pq->client_addr_len);

            if (ret == SOCKET_ERROR) {
                fprintf(stderr, "**** 转发响应给客户端失败, error %d\n", WSAGetLastError());
            } else {
                if (debug_level >= 1) {
                    printf("  -> 已转发响应给客户端, OK!\n");
                }
            }

            /* 从待转发列表中移除 */
            remove_pending(resp_id);
        }
    }

    /* ==================== 清理资源 ==================== */
    free_relay_table();
    free(pending);
    closesocket(listen_sock);
    closesocket(upstream_sock);
    WSACleanup();

    return 0;
}
