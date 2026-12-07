#!/bin/sh
# Build + ad-hoc sign exytouchd (armv7 iOS 9) with stub dylibs; prints cdhash into exytouchd.cdhash
set -e
D=$(cd "$(dirname "$0")" && pwd); R=$(cd "$D/.." && pwd); LD=${LD64:-$R/build/bin/ld64}; CS=$R/tools/codesign.py
OUT=$R/build/iosbin; mkdir -p $OUT; cp $D/exytouchd.c $D/gputest.h $D/exytouchd.ent $OUT/; D=$OUT
CF="--target=armv7-apple-ios9.0 -mthumb -Os -Wall -fno-stack-protector"
L="-arch armv7 -ios_version_min 9.0"
cd $D
cat > libSystem.c <<'C'
void open(void){} void write(void){} void usleep(void){} void snprintf(void){} void sysctlbyname(void){}
int mach_task_self_; void mach_absolute_time(void){} void fork(void){} void setsid(void){} void proc_listallpids(void){} void proc_name(void){} void getifaddrs(void){} void freeifaddrs(void){} void bootstrap_look_up(void){} int bootstrap_port; void task_get_special_port(void){} void task_for_pid(void){} void strcmp(void){} void memcmp(void){} void task_set_special_port(void){} void _exit(void){} void strlen(void){} void memset(void){} void memcpy(void){}
__asm__(".align 2\n.globl dyld_stub_binder\ndyld_stub_binder:\n bx lr\n");
C
clang $CF -fno-builtin -c libSystem.c -o libSystem.o
$LD $L -dylib -install_name /usr/lib/libSystem.B.dylib -o libSystem.B.dylib libSystem.o 2>&1 | grep -v "directory not found" || true
cat > IOKit.c <<'C'
int kIOMasterPortDefault;
void IOServiceMatching(void){} void IOServiceGetMatchingService(void){} void IOObjectRelease(void){}
void IOServiceOpen(void){} void IOConnectCallMethod(void){} void IOConnectMapMemory(void){}
void IORegistryEntryGetRegistryEntryID(void){} void IOHIDUserDeviceCreate(void){}
void IOHIDEventSystemClientCreate(void){} void IOHIDEventSystemClientDispatchEvent(void){}
void IOHIDEventSystemClientCreateWithType(void){} void IOHIDUserDeviceHandleReport(void){}
void IOHIDEventCreateDigitizerEvent(void){} void IOHIDEventCreateDigitizerFingerEvent(void){}
void IOHIDEventCreateKeyboardEvent(void){} void IOHIDEventAppendEvent(void){}
void IOHIDEventSetIntegerValue(void){} void IOHIDEventSetSenderID(void){}
C
clang $CF -c IOKit.c -o IOKit.o
$LD $L -dylib -install_name /System/Library/Frameworks/IOKit.framework/Versions/A/IOKit -o IOKit.dylib IOKit.o libSystem.B.dylib 2>&1 | grep -v "directory not found" || true
cat > CoreFoundation.c <<'C'
void *kCFBooleanTrue; int kCFTypeDictionaryKeyCallBacks; int kCFTypeDictionaryValueCallBacks;
void CFDictionaryCreateMutable(void){} void CFDictionarySetValue(void){} void CFDataCreate(void){}
void CFStringCreateWithCString(void){} void CFNumberCreate(void){} void CFRelease(void){}
void CFArrayGetCount(void){} void CFArrayGetValueAtIndex(void){} void CFStringGetCString(void){}
C
clang $CF -c CoreFoundation.c -o CoreFoundation.o
$LD $L -dylib -install_name /System/Library/Frameworks/CoreFoundation.framework/CoreFoundation -o CoreFoundation.dylib CoreFoundation.o libSystem.B.dylib 2>&1 | grep -v "directory not found" || true
cat > SC.c <<'C'
void SCDynamicStoreCreate(void){} void SCDynamicStoreCopyKeyList(void){}
C
clang $CF -c SC.c -o SC.o
$LD $L -dylib -install_name /System/Library/Frameworks/SystemConfiguration.framework/SystemConfiguration -o SC.dylib SC.o libSystem.B.dylib 2>&1 | grep -v "directory not found" || true
clang $CF -c exytouchd.c -o exytouchd.o
rm -f exytouchd
$LD $L -execute -pie -o exytouchd exytouchd.o libSystem.B.dylib IOKit.dylib CoreFoundation.dylib SC.dylib 2>&1 | grep -v "directory not found" || true
[ -f exytouchd ] || { echo "exytouchd link FAILED"; exit 1; }
python3 $CS exytouchd --ident com.exy.exytouchd --ent exytouchd.ent > exytouchd.cdhash
echo "exytouchd cdhash: $(cat exytouchd.cdhash)"
