// SPDX-License-Identifier: GPL-2.0-only
// Privileged half (cap_bpf + cap_perfmon). Attaches the QAM filter to every Steam
// Controller interface and prints one event per line on stdout:
//   down | up        button state, combined over all controllers
//   devices <n>      number of filtered interfaces
//   error <text>     something could not be attached
// Exits when stdin closes; the kernel then detaches the filters by itself.
#include <bpf/bpf.h>
#include <bpf/libbpf.h>
#include <dirent.h>
#include <errno.h>
#include <linux/netlink.h>
#include <poll.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#define HID_DIR "/sys/bus/hid/devices"
#define MAX_DEVICES 32

static const unsigned char filter_object[] = {
#embed "qam.bpf.o"
};

struct device {
	int id; // kernel HID id, never reused; 0 = free slot
	bool held;
	bool seen;
	struct bpf_object *object;
	struct bpf_link *link;
	struct ring_buffer *events;
};

static struct device devices[MAX_DEVICES];
static bool reported_held;

static void report_held(void)
{
	bool any = false;

	for (int i = 0; i < MAX_DEVICES; i++)
		any |= devices[i].id && devices[i].held;
	if (any != reported_held) {
		reported_held = any;
		puts(any ? "down" : "up");
	}
}

static int on_event(void *ctx, void *data, size_t size)
{
	struct device *dev = ctx;

	if (size >= 1) {
		dev->held = *(unsigned char *)data;
		report_held();
	}
	return 0;
}

static void detach(struct device *dev)
{
	ring_buffer__free(dev->events);
	bpf_link__destroy(dev->link);
	bpf_object__close(dev->object);
	*dev = (struct device){0};
}

static int attach(struct device *dev, int id)
{
	struct bpf_map *ops, *events;
	size_t size = 0;
	int *hid_id;
	int err;

	dev->id = id;
	dev->seen = true;
	dev->object = bpf_object__open_mem(filter_object, sizeof(filter_object), NULL);
	if (!dev->object)
		goto fail;

	ops = bpf_object__find_map_by_name(dev->object, "qam_ops");
	events = bpf_object__find_map_by_name(dev->object, "events");
	hid_id = ops ? bpf_map__initial_value(ops, &size) : NULL;
	if (!hid_id || !events || size < sizeof(*hid_id)) {
		errno = EINVAL;
		goto fail;
	}
	*hid_id = id; // first member of struct hid_bpf_ops in qam.bpf.c

	if (bpf_object__load(dev->object))
		goto fail;
	// Listen before attaching so that no press can be missed.
	dev->events = ring_buffer__new(bpf_map__fd(events), on_event, dev, NULL);
	if (!dev->events)
		goto fail;
	dev->link = bpf_map__attach_struct_ops(ops);
	if (!dev->link)
		goto fail;
	return 0;

fail:
	err = errno;
	detach(dev);
	return err ? err : EINVAL;
}

// Returns the HID id if this sysfs entry ("BUS:VID:PID.ID") is a controller, else 0.
static int controller_id(const char *name)
{
	unsigned int bus, vendor, product, id, interface;
	char path[512];
	FILE *file;
	int fields;

	if (sscanf(name, "%x:%x:%x.%x", &bus, &vendor, &product, &id) != 4)
		return 0;
	if (vendor != 0x28de || product < 0x1302 || product > 0x1305)
		return 0;

	// hidraw shows up once the kernel has parsed the device. Attaching earlier
	// would size the BPF data buffer wrongly.
	snprintf(path, sizeof(path), HID_DIR "/%s/hidraw", name);
	if (access(path, F_OK))
		return 0;

	if (product == 0x1304 || product == 0x1305) {
		// Pucks: only interfaces 2-5 are controller slots.
		snprintf(path, sizeof(path), HID_DIR "/%s/../bInterfaceNumber", name);
		file = fopen(path, "r");
		if (!file)
			return 0;
		fields = fscanf(file, "%x", &interface);
		fclose(file);
		if (fields != 1 || interface < 2 || interface > 5)
			return 0;
	}
	return (int)id;
}

static void scan(void)
{
	static int reported_count = -1;
	struct dirent *entry;
	int count = 0;
	DIR *dir = opendir(HID_DIR);

	if (!dir) {
		printf("error cannot read %s: %s\n", HID_DIR, strerror(errno));
		return;
	}
	for (int i = 0; i < MAX_DEVICES; i++)
		devices[i].seen = false;

	while ((entry = readdir(dir))) {
		struct device *slot = NULL;
		int id = controller_id(entry->d_name);
		int err;

		if (!id)
			continue;
		for (int i = 0; i < MAX_DEVICES; i++) {
			if (devices[i].id == id) {
				slot = &devices[i];
				break;
			}
			if (!devices[i].id && !slot)
				slot = &devices[i];
		}
		if (!slot)
			continue;
		if (slot->id == id) {
			slot->seen = true;
			continue;
		}
		err = attach(slot, id);
		if (err)
			printf("error cannot attach to controller: %s\n",
			       err == EPERM ? "no permission. Run \"make install\", then start "
					      "the installed quick-access-remap, not the one in build/"
					    : strerror(err));
	}
	closedir(dir);

	for (int i = 0; i < MAX_DEVICES; i++) {
		if (devices[i].id && !devices[i].seen)
			detach(&devices[i]);
		count += devices[i].id != 0;
	}
	report_held(); // an unplugged controller may have been holding the button
	if (count != reported_count) {
		reported_count = count;
		printf("devices %d\n", count);
	}
}

static int open_uevents(void)
{
	struct sockaddr_nl address = {.nl_family = AF_NETLINK, .nl_groups = 1};
	int fd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);

	if (fd >= 0 && bind(fd, (struct sockaddr *)&address, sizeof(address))) {
		close(fd);
		return -1;
	}
	return fd;
}

// Drains pending kernel uevents; true if any of them concerns HID devices.
static bool hid_changed(int fd)
{
	char buffer[8192];
	bool changed = false;

	for (;;) {
		ssize_t length = recv(fd, buffer, sizeof(buffer) - 1, 0);

		if (length < 0) {
			if (errno == EINTR)
				continue;
			if (errno == ENOBUFS) { // events were dropped, so rescan
				changed = true;
				continue;
			}
			return changed;
		}
		buffer[length] = '\0';
		for (char *p = buffer; p < buffer + length; p += strlen(p) + 1)
			if (!strcmp(p, "SUBSYSTEM=hid") || !strcmp(p, "SUBSYSTEM=hidraw"))
				changed = true;
	}
}

int main(void)
{
	int uevents;

	setvbuf(stdout, NULL, _IOLBF, 0);

	uevents = open_uevents();
	if (uevents < 0) {
		printf("error cannot watch for controllers: %s\n", strerror(errno));
		return 1;
	}
	scan();

	for (;;) {
		struct pollfd fds[2 + MAX_DEVICES] = {
			{.fd = STDIN_FILENO, .events = POLLIN},
			{.fd = uevents, .events = POLLIN},
		};
		struct device *owners[MAX_DEVICES];
		int count = 0;

		for (int i = 0; i < MAX_DEVICES; i++) {
			if (!devices[i].id)
				continue;
			owners[count] = &devices[i];
			fds[2 + count++] = (struct pollfd){
				.fd = ring_buffer__epoll_fd(devices[i].events),
				.events = POLLIN,
			};
		}

		if (poll(fds, 2 + count, -1) < 0) {
			if (errno == EINTR)
				continue;
			return 1;
		}
		if (fds[0].revents) {
			char discard[64];

			if (read(STDIN_FILENO, discard, sizeof(discard)) <= 0)
				return 0;
		}
		for (int i = 0; i < count; i++)
			if (fds[2 + i].revents)
				ring_buffer__consume(owners[i]->events);
		if (fds[1].revents && hid_changed(uevents))
			scan();
	}
}
