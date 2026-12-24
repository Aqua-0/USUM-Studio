.syntax unified
.arm
.section .text.plugin_compat, "ax", %progbits
.align 2

.global Cutscene3gx_MapProcessMemoryExV1
.type Cutscene3gx_MapProcessMemoryExV1, %function
Cutscene3gx_MapProcessMemoryExV1:
  push {r4, lr}
  ldr r4, [sp, #8]
  svc 0xa0
  pop {r4, pc}
.size Cutscene3gx_MapProcessMemoryExV1, . - Cutscene3gx_MapProcessMemoryExV1

