/* SPDX-License-Identifier: MIT */
/*
 * Stand-in for /usr/sbin/BlueTool.
 *
 * bluetoothd asks com.apple.BlueTool to start the Bluetooth chip and to load its firmware. Apple's tool only knows
 * Broadcom chips. Here the kernel has done all of that already (bsd/dev/sweet_bt.c, sweetbt=1), so every request gets
 * "result" = 0. That this is enough was found by Bergamota (ry-diffusion) and DC28088/ios-sweet.
 */
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <xpc/xpc.h>

/* sys/kern_control.h, sys/sys_domain.h: not in the iOS SDK */
struct ctl_info { uint32_t ctl_id; char ctl_name[96]; };
#define CTLIOCGINFO _IOWR('N', 3, struct ctl_info)
#define SYSPROTO_CONTROL 2

/*
 * The kernel starts the chip some seconds after the system (sweetwlandelay); bluetoothd asks earlier, found no
 * transport and ended itself ("Bluetooth fatal error", reason 1201) once in every start. So the first answer waits
 * until the kernel has registered the transport, at most 20 s.
 */
static void
wait_for_chip(void)
{
	static int there;
	int s = there ? -1 : socket(PF_SYSTEM, SOCK_DGRAM, SYSPROTO_CONTROL);
	if (s < 0) return;
	for (int i = 0; i < 200 && !there; i++) {
		struct ctl_info c = { 0 };
		strlcpy(c.ctl_name, "com.apple.uart.bluetooth", sizeof(c.ctl_name));
		there = ioctl(s, CTLIOCGINFO, &c) == 0;
		if (!there) usleep(100000);
	}
	close(s);
}

static void
answer(xpc_connection_t peer, xpc_object_t request)
{
	xpc_object_t reply = xpc_get_type(request) == XPC_TYPE_DICTIONARY ? xpc_dictionary_create_reply(request) : NULL;
	if (reply == NULL) return;
	wait_for_chip();
	xpc_dictionary_set_int64(reply, "result", 0);
	xpc_dictionary_set_string(reply, "output", "");
	xpc_dictionary_set_string(reply, "firmware", "WCN3990");
	xpc_dictionary_set_string(reply, "manufacturer", "Qualcomm");
	/* the address the caller names is the one the kernel gave the chip: both read the device tree */
	xpc_object_t args = xpc_dictionary_get_value(request, "kMsgArgs"), address = xpc_dictionary_get_value(request, "btaddress");
	if (address == NULL && args != NULL && xpc_get_type(args) == XPC_TYPE_DICTIONARY)
		address = xpc_dictionary_get_value(args, "btaddress");
	if (address != NULL) xpc_dictionary_set_value(reply, "btaddress", address);
	xpc_connection_send_message(peer, reply);
	xpc_release(reply);
}

int
main(int argc, char **argv)
{
	if (argc > 1 && strcmp(argv[1], "-R")) {
		fputs("BlueTool: the kernel starts the Bluetooth chip; nothing to do\n", stderr);
		return 0;
	}
	/* there on iOS too, only the SDK hides it */
	xpc_connection_t (*serve)(const char *, dispatch_queue_t, uint64_t) =
	    (xpc_connection_t (*)(const char *, dispatch_queue_t, uint64_t))dlsym(RTLD_DEFAULT, "xpc_connection_create_mach_service");
	xpc_connection_t service = serve ? serve("com.apple.BlueTool", dispatch_get_main_queue(), 1 /* listener */) : NULL;
	if (service == NULL) return 1;
	xpc_connection_set_event_handler(service, ^(xpc_object_t peer) {
		if (xpc_get_type(peer) != XPC_TYPE_CONNECTION) return;
		xpc_connection_set_event_handler((xpc_connection_t)peer, ^(xpc_object_t request) { answer((xpc_connection_t)peer, request); });
		xpc_connection_resume((xpc_connection_t)peer);
	});
	xpc_connection_resume(service);
	dispatch_main();
}
