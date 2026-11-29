
```
UDPObject / TCPObject
        │ NetworkPacketContext
        ▼
    IPv4Object
        │
        ├─ 本机地址 → 本地接收分发
        ├─ 广播地址 → 广播 MAC
        ├─ 同网段   → 目标 IP 是下一跳
        └─ 不同网段 → 网关 IP 是下一跳
                          │
                    查询 ARP 缓存
                          │
               ┌──────────┴──────────┐
             已解析                 未解析
               │                      │
            组成帧           保存报文、请求解析
               │                      │
               │              得到 MAC 后再发送
               └──────────┬───────────┘
                          ▼
                    LinkDevice::Send()
```
