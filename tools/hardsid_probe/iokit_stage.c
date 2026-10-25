// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// iokit_stage: a staged, journalled walk through opening a HardSID 4U with IOKit directly.
//
// Why this exists: on macOS 26.6.2 libusb's interface claim panicked the kernel inside
// IOUSBHostFamily (docs/hardsid-usb.md, "The claim panics macOS"). To find the one call
// that does it, this tool makes one IOKit call per numbered step, and writes a line to a
// journal file BEFORE each call, forced to the disk with F_FULLFSYNC, so that after a
// panic the last line of the journal names the call that never returned.
//
// It is a bring-up experiment, not part of the build: compile it by hand,
//
//   clang -Wall -Wextra -O0 -g -o build/hardsid-bringup/iokit_stage \
//       tools/hardsid_probe/iokit_stage.c -framework IOKit -framework CoreFoundation
//
// and run it with the last step to take:
//
//   iokit_stage --journal FILE --upto N [--skip-pipe-props] [--read-status]
//
// Steps (each only runs when N reaches it):
//   1  find the device in the registry by VID 0x6581 / PID 0x8580
//   2  create the device plug-in and IOUSBDeviceInterface (no open)
//   3  read the cached descriptors: device ids, configuration count, and the whole
//      configuration descriptor through GetConfigurationDescriptorPtr (hex dump)
//   4  USBDeviceOpen
//   5  GetConfiguration, and SetConfiguration(1) when it is not 1
//   6  find interface 0, create its plug-in and IOUSBInterfaceInterface (no open)
//   7  USBInterfaceOpen
//   8  GetNumEndpoints
//   9  GetPipeProperties (the old, non-V3 call) for each pipe, one journal line per pipe;
//      left out with --skip-pipe-props
//  10  with --read-status: one 64-byte ReadPipeTO from the bulk IN pipe (the unit's
//      status; nothing is sent to it). The pipe is taken from step 9, or with
//      --skip-pipe-props from the endpoint order in the configuration descriptor.
// Then everything opened is closed again, each close journalled too.
//
// Nothing here writes to the unit: no bulk OUT, no register write, no sound.

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/usb/IOUSBLib.h>

#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int journalFd = -1;

// One line to the journal and to stdout; the journal is on the disk when this returns.
static void journal(const char* format, ...) {
    char text[1024];
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    struct tm local;
    localtime_r(&now.tv_sec, &local);
    int used = (int)strftime(text, sizeof text, "%H:%M:%S", &local);
    used += snprintf(text + used, sizeof text - (size_t)used, ".%03ld  ", now.tv_nsec / 1000000);
    va_list args;
    va_start(args, format);
    used += vsnprintf(text + used, sizeof text - (size_t)used - 2, format, args);
    va_end(args);
    if (used > (int)sizeof text - 2) {
        used = (int)sizeof text - 2;
    }
    text[used++] = '\n';
    if (journalFd >= 0) {
        (void)!write(journalFd, text, (size_t)used);
        // fsync() alone leaves the data in the drive's cache on macOS.
        if (fcntl(journalFd, F_FULLFSYNC) != 0) {
            fsync(journalFd);
        }
    }
    fwrite(text, 1, (size_t)used, stdout);
    fflush(stdout);
}

static void hexDump(const char* label, const UInt8* bytes, int count) {
    for (int at = 0; at < count; at += 16) {
        char line[128];
        int used = snprintf(line, sizeof line, "%s %04x:", label, at);
        for (int i = at; i < at + 16 && i < count; ++i) {
            used += snprintf(line + used, sizeof line - (size_t)used, " %02x", bytes[i]);
        }
        journal("%s", line);
    }
}

int main(int argc, char** argv) {
    const char* journalPath = NULL;
    int upto = 0;
    int skipPipeProps = 0;
    int readStatus = 0;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--journal") == 0 && i + 1 < argc) {
            journalPath = argv[++i];
        } else if (strcmp(argv[i], "--upto") == 0 && i + 1 < argc) {
            upto = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--skip-pipe-props") == 0) {
            skipPipeProps = 1;
        } else if (strcmp(argv[i], "--read-status") == 0) {
            readStatus = 1;
        } else {
            fprintf(stderr, "usage: iokit_stage --journal FILE --upto N [--skip-pipe-props] [--read-status]\n");
            return 2;
        }
    }
    if (journalPath == NULL || upto < 1 || upto > 10) {
        fprintf(stderr, "usage: iokit_stage --journal FILE --upto N (1-10) [--skip-pipe-props] [--read-status]\n");
        return 2;
    }
    journalFd = open(journalPath, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (journalFd < 0) {
        perror(journalPath);
        return 2;
    }
    journal("==== iokit_stage pid %d: upto %d%s%s ====", (int)getpid(), upto,
            skipPipeProps ? " --skip-pipe-props" : "", readStatus ? " --read-status" : "");

    io_service_t service = IO_OBJECT_NULL;
    IOUSBDeviceInterface182** device = NULL;
    IOUSBInterfaceInterface190** interface = NULL;
    int deviceOpen = 0;
    int interfaceOpen = 0;
    int exitCode = 0;
    IOReturn kr;

    // Endpoint addresses in descriptor order, from step 3, to pick the bulk IN pipe when
    // step 9 is skipped.
    UInt8 descriptorEndpoints[16];
    int descriptorEndpointCount = 0;
    UInt8 statusPipe = 0;

    // ---- 1
    journal("BEGIN 1: IOServiceGetMatchingService(IOUSBHostDevice, idVendor 0x6581, idProduct 0x8580)");
    {
        CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");
        SInt32 vendor = 0x6581;
        SInt32 product = 0x8580;
        CFNumberRef vendorRef = CFNumberCreate(NULL, kCFNumberSInt32Type, &vendor);
        CFNumberRef productRef = CFNumberCreate(NULL, kCFNumberSInt32Type, &product);
        CFDictionarySetValue(match, CFSTR("idVendor"), vendorRef);
        CFDictionarySetValue(match, CFSTR("idProduct"), productRef);
        CFRelease(vendorRef);
        CFRelease(productRef);
        service = IOServiceGetMatchingService(kIOMainPortDefault, match);  // consumes match
    }
    journal("END   1: service %s", service != IO_OBJECT_NULL ? "found" : "NOT FOUND");
    if (service == IO_OBJECT_NULL) {
        exitCode = 1;
        goto done;
    }
    if (upto < 2) goto done;

    // ---- 2
    journal("BEGIN 2: IOCreatePlugInInterfaceForService(device) + QueryInterface(IOUSBDeviceInterface182)");
    {
        IOCFPlugInInterface** plugin = NULL;
        SInt32 score = 0;
        kr = IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID,
                                               &plugin, &score);
        journal("      2: IOCreatePlugInInterfaceForService -> 0x%08x", kr);
        if (kr != kIOReturnSuccess || plugin == NULL) {
            exitCode = 1;
            goto done;
        }
        HRESULT hr = (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID182),
                                               (LPVOID*)&device);
        (*plugin)->Release(plugin);
        journal("END   2: QueryInterface -> 0x%08x, device %s", (unsigned)hr, device ? "ok" : "NULL");
        if (hr != 0 || device == NULL) {
            exitCode = 1;
            goto done;
        }
    }
    if (upto < 3) goto done;

    // ---- 3
    journal("BEGIN 3: cached descriptors (GetDeviceVendor/Product/ReleaseNumber, GetNumberOfConfigurations, "
            "GetConfigurationDescriptorPtr(0)); no device request is sent");
    {
        UInt16 vendor = 0, product = 0, release = 0;
        UInt8 configs = 0, speed = 0;
        UInt32 location = 0;
        (*device)->GetDeviceVendor(device, &vendor);
        (*device)->GetDeviceProduct(device, &product);
        (*device)->GetDeviceReleaseNumber(device, &release);
        (*device)->GetLocationID(device, &location);
        (*device)->GetDeviceSpeed(device, &speed);
        kr = (*device)->GetNumberOfConfigurations(device, &configs);
        journal("      3: %04x:%04x release 0x%04x location 0x%08x speed %u configurations %u (0x%08x)", vendor,
                product, release, (unsigned)location, speed, configs, kr);
        IOUSBConfigurationDescriptorPtr config = NULL;
        journal("      3: calling GetConfigurationDescriptorPtr(0)");
        kr = (*device)->GetConfigurationDescriptorPtr(device, 0, &config);
        journal("      3: GetConfigurationDescriptorPtr -> 0x%08x, ptr %s", kr, config ? "ok" : "NULL");
        if (kr == kIOReturnSuccess && config != NULL) {
            const UInt8* bytes = (const UInt8*)config;
            int total = bytes[2] | (bytes[3] << 8);
            journal("      3: wTotalLength %d, bNumInterfaces %u, bConfigurationValue %u, bMaxPower %u", total,
                    bytes[4], bytes[5], bytes[8]);
            if (total > 512) {
                total = 512;
            }
            hexDump("      3: cfg", bytes, total);
            // Walk it for endpoint descriptors of the first alternate setting.
            int at = 0;
            int altSeen = -1;
            while (at + 2 <= total && bytes[at] >= 2) {
                UInt8 length = bytes[at];
                UInt8 type = bytes[at + 1];
                if (type == 4 && at + 9 <= total) {
                    altSeen = bytes[at + 3];
                    journal("      3: interface %u alt %u endpoints %u class %02x/%02x/%02x", bytes[at + 2],
                            bytes[at + 3], bytes[at + 4], bytes[at + 5], bytes[at + 6], bytes[at + 7]);
                } else if (type == 5 && at + 7 <= total) {
                    journal("      3:   endpoint 0x%02x attributes 0x%02x wMaxPacketSize %u bInterval %u (length %u)",
                            bytes[at + 2], bytes[at + 3], bytes[at + 4] | (bytes[at + 5] << 8), bytes[at + 6],
                            length);
                    if (altSeen == 0 && descriptorEndpointCount < 16) {
                        descriptorEndpoints[descriptorEndpointCount++] = bytes[at + 2];
                    }
                }
                at += length;
            }
        }
    }
    journal("END   3");
    if (upto < 4) goto done;

    // ---- 4
    journal("BEGIN 4: USBDeviceOpen");
    kr = (*device)->USBDeviceOpen(device);
    journal("END   4: USBDeviceOpen -> 0x%08x%s", kr, kr == kIOReturnExclusiveAccess ? " (exclusive access)" : "");
    if (kr != kIOReturnSuccess) {
        exitCode = 1;
        goto done;
    }
    deviceOpen = 1;
    if (upto < 5) goto done;

    // ---- 5
    journal("BEGIN 5: GetConfiguration");
    {
        UInt8 current = 0xff;
        kr = (*device)->GetConfiguration(device, &current);
        journal("      5: GetConfiguration -> 0x%08x, value %u", kr, current);
        if (kr != kIOReturnSuccess || current != 1) {
            journal("      5: calling SetConfiguration(1)");
            kr = (*device)->SetConfiguration(device, 1);
            journal("      5: SetConfiguration(1) -> 0x%08x", kr);
            if (kr != kIOReturnSuccess) {
                exitCode = 1;
                goto done;
            }
        }
    }
    journal("END   5");
    if (upto < 6) goto done;

    // ---- 6
    journal("BEGIN 6: CreateInterfaceIterator + plug-in + QueryInterface(IOUSBInterfaceInterface190); no open");
    {
        IOUSBFindInterfaceRequest request;
        request.bInterfaceClass = kIOUSBFindInterfaceDontCare;
        request.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
        request.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
        request.bAlternateSetting = kIOUSBFindInterfaceDontCare;
        io_iterator_t iterator = IO_OBJECT_NULL;
        kr = (*device)->CreateInterfaceIterator(device, &request, &iterator);
        journal("      6: CreateInterfaceIterator -> 0x%08x", kr);
        if (kr != kIOReturnSuccess) {
            exitCode = 1;
            goto done;
        }
        io_service_t interfaceService = IO_OBJECT_NULL;
        // The interface nub can appear a moment after SetConfiguration.
        for (int attempt = 0; attempt < 20 && interfaceService == IO_OBJECT_NULL; ++attempt) {
            interfaceService = IOIteratorNext(iterator);
            if (interfaceService == IO_OBJECT_NULL) {
                usleep(50000);
                IOObjectRelease(iterator);
                iterator = IO_OBJECT_NULL;
                kr = (*device)->CreateInterfaceIterator(device, &request, &iterator);
                if (kr != kIOReturnSuccess) {
                    break;
                }
            }
        }
        if (iterator != IO_OBJECT_NULL) {
            IOObjectRelease(iterator);
        }
        journal("      6: interface service %s", interfaceService != IO_OBJECT_NULL ? "found" : "NOT FOUND");
        if (interfaceService == IO_OBJECT_NULL) {
            exitCode = 1;
            goto done;
        }
        IOCFPlugInInterface** plugin = NULL;
        SInt32 score = 0;
        kr = IOCreatePlugInInterfaceForService(interfaceService, kIOUSBInterfaceUserClientTypeID,
                                               kIOCFPlugInInterfaceID, &plugin, &score);
        IOObjectRelease(interfaceService);
        journal("      6: IOCreatePlugInInterfaceForService -> 0x%08x", kr);
        if (kr != kIOReturnSuccess || plugin == NULL) {
            exitCode = 1;
            goto done;
        }
        HRESULT hr = (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID190),
                                               (LPVOID*)&interface);
        (*plugin)->Release(plugin);
        journal("END   6: QueryInterface -> 0x%08x, interface %s", (unsigned)hr, interface ? "ok" : "NULL");
        if (hr != 0 || interface == NULL) {
            exitCode = 1;
            goto done;
        }
    }
    if (upto < 7) goto done;

    // ---- 7
    journal("BEGIN 7: USBInterfaceOpen");
    kr = (*interface)->USBInterfaceOpen(interface);
    journal("END   7: USBInterfaceOpen -> 0x%08x%s", kr, kr == kIOReturnExclusiveAccess ? " (exclusive access)" : "");
    if (kr != kIOReturnSuccess) {
        exitCode = 1;
        goto done;
    }
    interfaceOpen = 1;
    if (upto < 8) goto done;

    // ---- 8
    UInt8 endpoints = 0;
    journal("BEGIN 8: GetNumEndpoints");
    kr = (*interface)->GetNumEndpoints(interface, &endpoints);
    journal("END   8: GetNumEndpoints -> 0x%08x, %u endpoints", kr, endpoints);
    if (kr != kIOReturnSuccess) {
        exitCode = 1;
        goto done;
    }
    if (upto < 9) goto done;

    // ---- 9
    if (skipPipeProps) {
        journal("SKIP  9: GetPipeProperties left out; pipes taken from the descriptor order");
        for (int i = 0; i < descriptorEndpointCount; ++i) {
            if (descriptorEndpoints[i] == 0x81) {
                statusPipe = (UInt8)(i + 1);
            }
        }
        journal("      9: bulk IN 0x81 assumed at pipe %u of %d", statusPipe, descriptorEndpointCount);
    } else {
        for (UInt8 pipe = 1; pipe <= endpoints; ++pipe) {
            UInt8 direction = 0, number = 0, type = 0, interval = 0;
            UInt16 maxPacket = 0;
            journal("BEGIN 9: GetPipeProperties(pipe %u) (the old call, not V3)", pipe);
            kr = (*interface)->GetPipeProperties(interface, pipe, &direction, &number, &type, &maxPacket, &interval);
            journal("END   9: pipe %u -> 0x%08x: direction %u number %u type %u maxPacket %u interval %u", pipe, kr,
                    direction, number, type, maxPacket, interval);
            if (kr == kIOReturnSuccess && direction == kUSBIn && number == 1 && type == kUSBBulk) {
                statusPipe = pipe;
            }
        }
    }
    if (upto < 10 || !readStatus) goto done;

    // ---- 10
    if (statusPipe == 0) {
        journal("SKIP 10: no bulk IN pipe known");
        exitCode = 1;
        goto done;
    }
    {
        UInt8 status[64];
        UInt32 size = sizeof status;
        memset(status, 0, sizeof status);
        journal("BEGIN 10: ReadPipeTO(pipe %u, 64 bytes, 250 ms / 250 ms)", statusPipe);
        kr = (*interface)->ReadPipeTO(interface, statusPipe, status, &size, 250, 250);
        journal("END   10: ReadPipeTO -> 0x%08x, %u bytes", kr, (unsigned)size);
        if (kr == kIOReturnSuccess && size > 0) {
            hexDump("      10: status", status, (int)size);
            if (size >= 0x20) {
                journal("      10: pkgCount 0x%04x playCursor 0x%04x circBuffCursor 0x%04x sysMode 0x%04x",
                        status[0x18] | (status[0x19] << 8), status[0x1a] | (status[0x1b] << 8),
                        status[0x1c] | (status[0x1d] << 8), status[0x1e] | (status[0x1f] << 8));
            }
        } else {
            exitCode = 1;
        }
    }

done:
    if (interface != NULL) {
        if (interfaceOpen) {
            journal("BEGIN close: USBInterfaceClose");
            kr = (*interface)->USBInterfaceClose(interface);
            journal("END   close: USBInterfaceClose -> 0x%08x", kr);
        }
        (*interface)->Release(interface);
    }
    if (device != NULL) {
        if (deviceOpen) {
            journal("BEGIN close: USBDeviceClose");
            kr = (*device)->USBDeviceClose(device);
            journal("END   close: USBDeviceClose -> 0x%08x", kr);
        }
        (*device)->Release(device);
    }
    if (service != IO_OBJECT_NULL) {
        IOObjectRelease(service);
    }
    journal("==== done, exit %d ====", exitCode);
    close(journalFd);
    return exitCode;
}
