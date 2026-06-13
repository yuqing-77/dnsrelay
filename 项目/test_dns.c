/* 最简 DNS 查询测试 - 发一个 A 记录查询给 127.0.0.1:53，看能不能收到回复 */
#include <stdio.h>
#include <string.h>
#include <winsock2.h>
#pragma comment(lib, "ws2_32.lib")

int main() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);

    /* 设置接收超时 3 秒 */
    int timeout = 3000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));

    /* 目标: 127.0.0.1:53 */
    struct sockaddr_in dest;
    memset(&dest, 0, sizeof(dest));
    dest.sin_family = AF_INET;
    dest.sin_addr.s_addr = inet_addr("127.0.0.1");
    dest.sin_port = htons(53);

    /* 构造一个最简 DNS 查询: www.baidu.com A 记录 */
    unsigned char query[] = {
        0xAA, 0xBB,             /* ID */
        0x01, 0x00,             /* Flags: standard query, RD=1 */
        0x00, 0x01,             /* QDCOUNT=1 */
        0x00, 0x00, 0x00, 0x00, /* ANCOUNT, NSCOUNT, ARCOUNT */
        /* QNAME: www.baidu.com */
        0x03, 'w', 'w', 'w',
        0x05, 'b', 'a', 'i', 'd', 'u',
        0x03, 'c', 'o', 'm',
        0x00,
        /* QTYPE=A(1), QCLASS=IN(1) */
        0x00, 0x01, 0x00, 0x01
    };

    printf("Sending DNS query to 127.0.0.1:53 ...\n");
    int ret = sendto(sock, (char *)query, sizeof(query), 0,
                     (struct sockaddr *)&dest, sizeof(dest));
    printf("sendto returned: %d\n", ret);

    /* 等待回复 */
    unsigned char buf[512];
    struct sockaddr_in from;
    int fromlen = sizeof(from);
    int n = recvfrom(sock, (char *)buf, 512, 0, (struct sockaddr *)&from, &fromlen);

    if (n == SOCKET_ERROR) {
        printf("recvfrom failed: %d\n", WSAGetLastError());
    } else {
        printf("Received %d bytes from %s:%d\n", n, inet_ntoa(from.sin_addr), ntohs(from.sin_port));
        printf("Response ID: %02x%02x\n", buf[0], buf[1]);
        printf("Flags: %02x%02x\n", buf[2], buf[3]);
        printf("ANCOUNT: %02x%02x\n", buf[6], buf[7]);
    }

    closesocket(sock);
    WSACleanup();
    return 0;
}
