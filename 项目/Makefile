# DNS Relay Server - Makefile
# 计算机网络课程设计
#
# 编译环境: MinGW (gcc)
# 编译命令: make
# 清理命令: make clean

CC = gcc
CFLAGS = -Wall -O2
LDFLAGS = -lws2_32
TARGET = dnsrelay.exe
SRC = dnsrelay.c

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

clean:
	rm -f $(TARGET)

.PHONY: all clean
