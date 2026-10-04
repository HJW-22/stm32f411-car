# read_state.gdb —— 读车此刻的 ESP 驱动运行时状态
# 目的：车连不上时，用 SWD 直接看 s_state / s_errcode / s_step，而不是猜
set pagination off
set confirm off
set print pretty off

target extended-remote localhost:3333
monitor reset halt
echo \n=== 已连上目标，开始读变量 ===\n

echo \n--- ESP 连接状态 ---\n
printf "s_state      = %d   (0=OFFLINE 1=ONLINE)\n", s_state
printf "s_connecting = %d   (1=正在连接)\n", s_connecting
printf "s_step       = %d   (连接流程走到第几步)\n", s_step
printf "s_errcode    = %d\n", s_errcode
printf "s_passthrough= %d   (1=已进透传)\n", s_passthrough
printf "s_lost       = %d\n", s_lost
printf "s_boot_done  = %d\n", s_boot_done
printf "s_retry_at   = %u  (ms)\n", s_retry_at

echo \n--- ESP 收到的最后一段原始应答（最关键）---\n
printf "s_last_rsp = \"%s\"\n", s_last_rsp

echo \n--- 计数器 ---\n
printf "s_cmd_cnt  = %u   (累计发出的 AT 条数)\n", s_cmd_cnt
printf "s_busy_cnt = %u\n", s_busy_cnt
printf "s_ovf_cnt  = %u   (接收溢出)\n", s_ovf_cnt
printf "s_rx_len   = %u\n", s_rx_len
printf "s_rd       = %u\n", s_rd

echo \n--- 本机 IP / 当前系统时间 ---\n
printf "s_ip = \"%s\"\n", s_ip
printf "bsp_millis() = %u\n", bsp_millis()

echo \n=== 读完 ===\n
detach
quit
