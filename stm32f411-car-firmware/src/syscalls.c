/**
 * @file    syscalls.c
 * @brief   newlib 系统调用桩
 *
 * 裸机上没有文件系统 / 进程 / 堆管理，newlib 需要这些桩才能链接干净。
 *   - _write  已在 bsp.c 里重定向到 USART1（printf 用）
 *   - _sbrk   给 malloc 提供堆（用的是链接脚本里的 ._user_heap_stack）
 *   - 其余    返回失败即可；不写这些的话链接器会刷一屏 "is not implemented" 告警
 */
#include <sys/stat.h>
#include <errno.h>
#include <stdint.h>

extern uint8_t _end;     /* 链接脚本里的堆起始（.bss 末尾）*/
extern uint8_t _estack;  /* 链接脚本里的栈顶（RAM 末尾）  */

int _close(int file)              { (void)file; errno = EBADF; return -1; }
int _fstat(int file, struct stat *st)
{
  (void)file;
  st->st_mode = S_IFCHR;          /* 当字符设备（串口） */
  return 0;
}
int _isatty(int file)             { (void)file; return 1; }
int _lseek(int file, int ptr, int dir) { (void)file; (void)ptr; (void)dir; return 0; }
int _read(int file, char *ptr, int len) { (void)file; (void)ptr; (void)len; return 0; }
int _getpid(void)                 { return 1; }
int _kill(int pid, int sig)       { (void)pid; (void)sig; errno = EINVAL; return -1; }

/* 堆：从 _end 往上涨，碰到栈顶就失败 */
void *_sbrk(int incr)
{
  static uint8_t *heap = 0;
  uint8_t *prev;

  if (heap == 0) heap = &_end;
  if (heap + incr > &_estack) { errno = ENOMEM; return (void *)-1; }

  prev = heap;
  heap += incr;
  return prev;
}
