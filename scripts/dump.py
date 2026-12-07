#!/usr/bin/env python3
"""Post-mortem dump via lk2nd: shim counters, display log, eMMC log, exception ring, kernel RAM log.
usage: dump.py [tail_chars]"""
import struct,subprocess,sys
import os
W=os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),'build')
syms={l.split()[1]:int(l.split()[0],16) for l in open(f'{W}/syms.txt')}
def dump(name,n):
    subprocess.run(['fastboot','oem','debug','dump',hex(syms[name]-0x60000000),hex(n)],capture_output=True)
    subprocess.run(['fastboot','get_staged',f'{W}/.d.bin'],capture_output=True)
    return open(f'{W}/.d.bin','rb').read()
d=dump('exy_dbg',0x80); w=struct.unpack_from('<18I',d)
print('timer sets',w[0],'decirq',w[14])
if 'exy_disp_log' in syms:
    k="magic started self swaps last_pa last_len copied vsyncs ticks no_gate clients tc fb_va fail s278 pad".split()
    print('disp',{a:hex(b) for a,b in zip(k,struct.unpack_from('<16I',dump('exy_disp_log',0x40)))})
if 'exy_smp_status' in syms:
    e=struct.unpack_from('<4I',dump('exy_smp_entered',0x10)); st=struct.unpack_from('<I',dump('exy_smp_started',4))[0]
    ss=struct.unpack_from('<8I',dump('exy_smp_status',0x20))
    if 'exy_smp_regs' in syms:
        g=struct.unpack_from('<64I',dump('exy_smp_regs',0x100))
        for c in range(8): print((' cpu%d entry mpidr cpsr sctlr actlr nsacr cpacr ttbr0 ttbr1:' if c<4 else ' cpu%d run sctlr actlr cpacr ttbr0 ttbr1 ttbcr dacr prrr:')%(c%4),' '.join('%08x'%x for x in g[c*8:c*8+8]))
    print('smp started',hex(st),'entered',e,'pmu',[hex(x) for x in ss[:4]],'cpustate',[hex(x) for x in ss[4:]])
d=dump('exy_emmc_log',0x20); print('emmc reads',struct.unpack_from('<I',d)[0],'errors',struct.unpack_from('<I',d,4)[0])
if 'exy_emmc_err' in syms:
    print('emmc first err lba,cnt,st,cpu,idx,va,status,idsts:',' '.join('%08x'%x for x in struct.unpack_from('<8I',dump('exy_emmc_err',0x20))))
d=dump('exy_exc_log',0x1c0); u=struct.unpack_from('<8I',d,0); print('undef last: lr %08x spsr %08x mpidr %08x user#%d insn@lr-4..: %08x %08x'%(u[0],u[1],u[3],u[7],u[5],u[6])); print('undef',struct.unpack_from('<I',d,0x10)[0],'pabt',struct.unpack_from('<I',d,0x50)[0],'dabt',struct.unpack_from('<I',d,0x90)[0])
if 'exy_fault_log' in syms:
    fl=dump('exy_fault_log',0x840); fc=struct.unpack_from('<I',fl)[0]
    print('user faults (failing):',fc)
    for i in range(min(fc,16)):
        r=struct.unpack_from('<32I',fl,64+i*128)
        print(' pid %d kr %d va %08x cpu %d | pc %08x lr %08x sp %08x cpsr %08x | dfar %08x dfsr %03x ifar %08x ifsr %03x slide %08x'%(r[0],r[1],r[2],r[3]&0xff,r[19],r[18],r[17],r[20],r[21],r[22],r[23],r[24],r[25]))
        print('   r0-r12:',' '.join('%08x'%x for x in r[4:17]))
l=dump('exy_log',0x40008); m,p=struct.unpack_from('<II',l)
txt=l[8:8+min(p,0x40000)].decode('latin1'); open(f'{W}/last.log','w').write(txt)
print('log bytes',p,'(full log in build/last.log)')
print(txt[-int(sys.argv[1]) if len(sys.argv)>1 else -1500:])
