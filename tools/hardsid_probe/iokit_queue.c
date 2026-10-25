// SPDX-License-Identifier: GPL-2.0-or-later
// SPDX-FileCopyrightText: Copyright (C) 2026 Max A. Vilkki a.k.a. codise
//
// iokit_queue: what do pkgCount and the two cursors of a HardSID 4U's status mean?
//
// A bring-up experiment like iokit_stage.c (same journal, same build line with this file's
// name). It claims the unit by the path that is known not to panic macOS (no pipe property
// query; pipe 1 is bulk IN 0x81, pipe 2 is bulk OUT 0x02), then:
//
//   1. reads the status;
//   2. with --abort-first, sends the abort block (FF FF FF FF + zeros) and reads the status
//      every 10 ms for 200 ms;
//   3. sends --packages N packages, each one a silent delay of --ms M milliseconds
//      (delay words only, then FF FF, then zeros: shape A), with a status read after each;
//   4. reads the status every --poll P ms until N * M ms + 1 s have gone by.
//
// Only delays are sent: no SID register is written and nothing should be heard.
//
//   iokit_queue --journal FILE [--abort-first] [--packages N] [--ms M] [--poll P]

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
static struct timespec startTime;

static double sinceStartMs(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)(now.tv_sec - startTime.tv_sec) * 1000.0 + (double)(now.tv_nsec - startTime.tv_nsec) / 1e6;
}

// One line to the journal and stdout. `sync` forces it to the disk first: used around the
// calls that could take the kernel down, not in the polling loop, where 5 ms a line would
// spoil the timing.
static void journalLine(int sync, const char* format, ...) {
    char text[512];
    int used = snprintf(text, sizeof text, "%9.3f ms  ", sinceStartMs());
    va_list args;
    va_start(args, format);
    used += vsnprintf(text + used, sizeof text - (size_t)used - 2, format, args);
    va_end(args);
    if (used > (int)sizeof text - 2) {
        used = (int)sizeof text - 2;
    }
    text[used++] = '\n';
    (void)!write(journalFd, text, (size_t)used);
    if (sync && fcntl(journalFd, F_FULLFSYNC) != 0) {
        fsync(journalFd);
    }
    fwrite(text, 1, (size_t)used, stdout);
    fflush(stdout);
}

static IOUSBInterfaceInterface190** interface = NULL;

static int readStatus(const char* label, int sync) {
    UInt8 status[64];
    UInt32 size = sizeof status;
    IOReturn kr = (*interface)->ReadPipeTO(interface, 1, status, &size, 250, 250);
    if (kr != kIOReturnSuccess || size < 0x20) {
        journalLine(1, "%s: status read failed 0x%08x (%u bytes)", label, kr, (unsigned)size);
        return -1;
    }
    journalLine(sync, "%s: pkgCount 0x%04x  play 0x%04x  circ 0x%04x  mode 0x%04x  [0x20..] %02x %02x %02x %02x", label,
                status[0x18] | (status[0x19] << 8), status[0x1a] | (status[0x1b] << 8),
                status[0x1c] | (status[0x1d] << 8), status[0x1e] | (status[0x1f] << 8), status[0x20], status[0x21],
                status[0x22], status[0x23]);
    return status[0x18] | (status[0x19] << 8);
}

static int sendPackage(const char* label, const UInt8* package) {
    journalLine(1, "BEGIN WritePipeTO %s: %02x %02x %02x %02x %02x %02x %02x %02x ...", label, package[0], package[1],
                package[2], package[3], package[4], package[5], package[6], package[7]);
    IOReturn kr = (*interface)->WritePipeTO(interface, 2, (void*)package, 512, 250, 250);
    journalLine(1, "END   WritePipeTO -> 0x%08x", kr);
    return kr == kIOReturnSuccess ? 0 : -1;
}

int main(int argc, char** argv) {
    const char* journalPath = NULL;
    int abortFirst = 0;
    int packages = 4;
    int ms = 250;
    int poll = 50;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--journal") == 0 && i + 1 < argc) {
            journalPath = argv[++i];
        } else if (strcmp(argv[i], "--abort-first") == 0) {
            abortFirst = 1;
        } else if (strcmp(argv[i], "--packages") == 0 && i + 1 < argc) {
            packages = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--ms") == 0 && i + 1 < argc) {
            ms = atoi(argv[++i]);
        } else if (strcmp(argv[i], "--poll") == 0 && i + 1 < argc) {
            poll = atoi(argv[++i]);
        } else {
            fprintf(stderr, "usage: iokit_queue --journal FILE [--abort-first] [--packages N] [--ms M] [--poll P]\n");
            return 2;
        }
    }
    // Never more than 8 packages: the ring holds 16 and writing to a full one is untested.
    if (journalPath == NULL || packages < 0 || packages > 8 || ms < 1 || ms > 2000 || poll < 5) {
        fprintf(stderr, "usage: iokit_queue --journal FILE [--abort-first] [--packages 0-8] [--ms 1-2000] [--poll >=5]\n");
        return 2;
    }
    journalFd = open(journalPath, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (journalFd < 0) {
        perror(journalPath);
        return 2;
    }
    clock_gettime(CLOCK_MONOTONIC, &startTime);
    journalLine(1, "==== iokit_queue pid %d: %s%d packages of %d ms, poll %d ms ====", (int)getpid(),
                abortFirst ? "abort first, " : "", packages, ms, poll);

    int exitCode = 1;
    IOUSBDeviceInterface182** device = NULL;
    int deviceOpen = 0;
    int interfaceOpen = 0;

    CFMutableDictionaryRef match = IOServiceMatching("IOUSBHostDevice");
    SInt32 vendor = 0x6581;
    SInt32 product = 0x8580;
    CFNumberRef vendorRef = CFNumberCreate(NULL, kCFNumberSInt32Type, &vendor);
    CFNumberRef productRef = CFNumberCreate(NULL, kCFNumberSInt32Type, &product);
    CFDictionarySetValue(match, CFSTR("idVendor"), vendorRef);
    CFDictionarySetValue(match, CFSTR("idProduct"), productRef);
    CFRelease(vendorRef);
    CFRelease(productRef);
    io_service_t service = IOServiceGetMatchingService(0, match);
    if (service == IO_OBJECT_NULL) {
        journalLine(1, "no HardSID 4U found");
        goto done;
    }
    {
        IOCFPlugInInterface** plugin = NULL;
        SInt32 score = 0;
        IOReturn kr = IOCreatePlugInInterfaceForService(service, kIOUSBDeviceUserClientTypeID, kIOCFPlugInInterfaceID,
                                                        &plugin, &score);
        IOObjectRelease(service);
        if (kr != kIOReturnSuccess || plugin == NULL) {
            journalLine(1, "device plug-in failed 0x%08x", kr);
            goto done;
        }
        (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBDeviceInterfaceID182), (LPVOID*)&device);
        (*plugin)->Release(plugin);
        if (device == NULL) {
            goto done;
        }
        kr = (*device)->USBDeviceOpen(device);
        if (kr != kIOReturnSuccess) {
            journalLine(1, "USBDeviceOpen failed 0x%08x", kr);
            goto done;
        }
        deviceOpen = 1;
        UInt8 configuration = 0;
        kr = (*device)->GetConfiguration(device, &configuration);
        if (kr != kIOReturnSuccess || configuration != 1) {
            kr = (*device)->SetConfiguration(device, 1);
            journalLine(1, "SetConfiguration(1) -> 0x%08x", kr);
            if (kr != kIOReturnSuccess) {
                goto done;
            }
        }
        IOUSBFindInterfaceRequest request;
        request.bInterfaceClass = kIOUSBFindInterfaceDontCare;
        request.bInterfaceSubClass = kIOUSBFindInterfaceDontCare;
        request.bInterfaceProtocol = kIOUSBFindInterfaceDontCare;
        request.bAlternateSetting = kIOUSBFindInterfaceDontCare;
        io_iterator_t iterator = IO_OBJECT_NULL;
        kr = (*device)->CreateInterfaceIterator(device, &request, &iterator);
        io_service_t interfaceService = kr == kIOReturnSuccess ? IOIteratorNext(iterator) : IO_OBJECT_NULL;
        if (iterator != IO_OBJECT_NULL) {
            IOObjectRelease(iterator);
        }
        if (interfaceService == IO_OBJECT_NULL) {
            journalLine(1, "no interface");
            goto done;
        }
        kr = IOCreatePlugInInterfaceForService(interfaceService, kIOUSBInterfaceUserClientTypeID,
                                               kIOCFPlugInInterfaceID, &plugin, &score);
        IOObjectRelease(interfaceService);
        if (kr != kIOReturnSuccess || plugin == NULL) {
            goto done;
        }
        (*plugin)->QueryInterface(plugin, CFUUIDGetUUIDBytes(kIOUSBInterfaceInterfaceID190), (LPVOID*)&interface);
        (*plugin)->Release(plugin);
        if (interface == NULL) {
            goto done;
        }
        kr = (*interface)->USBInterfaceOpen(interface);
        if (kr != kIOReturnSuccess) {
            journalLine(1, "USBInterfaceOpen failed 0x%08x", kr);
            goto done;
        }
        interfaceOpen = 1;
    }
    journalLine(1, "claimed");

    if (readStatus("start      ", 1) < 0) {
        goto done;
    }

    if (abortFirst) {
        UInt8 block[512];
        memset(block, 0, sizeof block);
        block[0] = block[1] = block[2] = block[3] = 0xff;
        if (sendPackage("abort block", block) != 0) {
            goto done;
        }
        for (int i = 0; i < 20; ++i) {
            readStatus("after abort", 0);
            usleep(10000);
        }
    }

    // One package: M ms of delay as "hi EF" words (hi * 256 cycles each) and one "lo EE"
    // word, never under 4 cycles, then FF FF, then zeros.
    UInt8 package[512];
    memset(package, 0, sizeof package);
    {
        long cycles = (long)ms * 1000;
        int at = 0;
        while (cycles >= 256) {
            long hi = cycles / 256;
            if (hi > 255) {
                hi = 255;
            }
            package[at++] = (UInt8)hi;
            package[at++] = 0xef;
            cycles -= hi * 256;
        }
        if (cycles >= 4) {
            package[at++] = (UInt8)cycles;
            package[at++] = 0xee;
        }
        package[at++] = 0xff;
        package[at++] = 0xff;
        journalLine(1, "package: %d words of delay for %d ms, then FF FF", at / 2 - 1, ms);
    }

    for (int i = 0; i < packages; ++i) {
        char label[32];
        snprintf(label, sizeof label, "package %d", i + 1);
        if (sendPackage(label, package) != 0) {
            goto done;
        }
        snprintf(label, sizeof label, "after send %d", i + 1);
        readStatus(label, 0);
    }

    {
        double until = sinceStartMs() + (double)packages * ms + 1000.0;
        while (sinceStartMs() < until) {
            readStatus("poll       ", 0);
            usleep((useconds_t)poll * 1000);
        }
    }
    readStatus("end        ", 1);
    exitCode = 0;

done:
    if (interface != NULL) {
        if (interfaceOpen) {
            (*interface)->USBInterfaceClose(interface);
        }
        (*interface)->Release(interface);
    }
    if (device != NULL) {
        if (deviceOpen) {
            (*device)->USBDeviceClose(device);
        }
        (*device)->Release(device);
    }
    journalLine(1, "==== done, exit %d ====", exitCode);
    close(journalFd);
    return exitCode;
}
