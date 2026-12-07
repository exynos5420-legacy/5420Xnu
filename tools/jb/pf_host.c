#include <stdio.h>
#include <stddef.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "patchfinder.h"
#include "mac_policy_ops.h"

int main(int argc, char** argv){
    // argv[1] = flat image, argv[2] = kbase hex, argv[3] = ksize hex
    uint32_t kbase = strtoul(argv[2],0,16);
    size_t ksize = strtoul(argv[3],0,16);
    FILE* f=fopen(argv[1],"rb"); fseek(f,0,SEEK_END); long n=ftell(f); fseek(f,0,SEEK_SET);
    uint8_t* kdata=malloc(ksize); memset(kdata,0,ksize);
    fread(kdata,1,(n<(long)ksize?n:(long)ksize),f); fclose(f);
    #define P(name,fn) do{ uint32_t o=fn(kbase,kdata,ksize); printf("%-34s %s\n", name, o?({static char b[16];sprintf(b,"%08x",kbase+o);b;}):"NOTFOUND"); }while(0)
    P("proc_enforce", find_proc_enforce);
    P("cs_enforcement_disable_amfi", find_cs_enforcement_disable_amfi);
    P("i_can_has_debugger_1", find_i_can_has_debugger_1);
    P("i_can_has_debugger_2", find_i_can_has_debugger_2);
    P("p_bootargs", find_p_bootargs_generic);
    P("vm_fault_enter", find_vm_fault_enter_patch);
    P("vm_map_enter", find_vm_map_enter_patch);
    P("vm_map_protect", find_vm_map_protect_patch);
    P("sandbox_call_i_can_has_debugger", find_sandbox_call_i_can_has_debugger);
    P("csops", find_csops);
    P("amfi_file_check_mmap", find_amfi_file_check_mmap);
    P("mount_90", find_mount_90);
    P("mount", find_mount);
    P("mapForIO", find_mapForIO);
    P("i_can_has_kernel_configuration_got", find_PE_i_can_has_kernel_configuration_got);
    P("lwvm_jump", find_lwvm_jump);
    P("sandbox_mac_policy_ops", find_sandbox_mac_policy_ops);
    P("tfp0_patch", find_tfp0_patch);
    printf("offsetof mpo_vnode_check_exec = %zu\n", offsetof(struct mac_policy_ops, mpo_vnode_check_exec));
    printf("offsetof mpo_file_check_mmap = %zu\n", offsetof(struct mac_policy_ops, mpo_file_check_mmap));
    printf("offsetof mpo_proc_check_fork = %zu\n", offsetof(struct mac_policy_ops, mpo_proc_check_fork));
    printf("offsetof mpo_cred_label_update_execve = %zu\n", offsetof(struct mac_policy_ops, mpo_cred_label_update_execve));
    return 0;
}
