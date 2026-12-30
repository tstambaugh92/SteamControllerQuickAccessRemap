// Do whatever you want (see README.md) or, at your option, GPL-2.0-only.
// Hides the Steam Controller's QAM button from everything above the kernel HID
// core and reports its presses to the helper. See AGENTS.md for the protocol.
#include <linux/bpf.h>
#include <bpf/bpf_helpers.h>
#include <bpf/bpf_tracing.h>

// Just the parts of the kernel types used here. libbpf matches them against the
// running kernel by name, so layouts do not have to agree.
#pragma clang attribute push(__attribute__((preserve_access_index)), apply_to = record)
struct hid_bpf_ctx {
	__s32 size;
};
#pragma clang attribute pop

enum hid_report_type {
	HID_INPUT_REPORT = 0,
	HID_OUTPUT_REPORT = 1,
	HID_FEATURE_REPORT = 2,
};

struct hid_bpf_ops {
	int hid_id; // must stay first: the helper fills it in before loading
	__u32 flags;
	int (*hid_device_event)(struct hid_bpf_ctx *ctx, enum hid_report_type type, __u64 source);
};

extern __u8 *hid_bpf_get_data(struct hid_bpf_ctx *ctx, unsigned int offset,
			      const __SIZE_TYPE__ __sz) __ksym;

#define REPORT_STATE 0x42
#define REPORT_STATE_BLE 0x45
#define REPORT_WIRELESS_X 0x46
#define REPORT_STATE_TIMESTAMP 0x47
#define REPORT_WIRELESS 0x79
#define WIRELESS_DISCONNECTED 1
#define QAM_BYTE 2
#define QAM_BIT 0x10

struct {
	__uint(type, BPF_MAP_TYPE_RINGBUF);
	__uint(max_entries, 4096);
} events SEC(".maps");

static __u8 held;

static __always_inline void set_held(__u8 now)
{
	if (now == held)
		return;
	// If the buffer is full, keep the old state so the next report retries.
	if (bpf_ringbuf_output(&events, &now, sizeof(now), 0) == 0)
		held = now;
}

SEC("struct_ops/hid_device_event")
int BPF_PROG(qam_event, struct hid_bpf_ctx *hctx, enum hid_report_type type)
{
	__u8 *data;

	if (type != HID_INPUT_REPORT || hctx->size < 2)
		return 0;

	data = hid_bpf_get_data(hctx, 0, QAM_BYTE + 1);
	if (!data)
		return 0;

	switch (data[0]) {
	case REPORT_STATE:
	case REPORT_STATE_BLE:
	case REPORT_STATE_TIMESTAMP:
		if (hctx->size <= QAM_BYTE)
			return 0;
		set_held(!!(data[QAM_BYTE] & QAM_BIT));
		data[QAM_BYTE] &= ~QAM_BIT;
		break;
	case REPORT_WIRELESS_X:
	case REPORT_WIRELESS:
		// Powered off mid-press: no release report will ever come.
		if (data[1] == WIRELESS_DISCONNECTED)
			set_held(0);
		break;
	}
	return 0; // 0 = pass the report on, size unchanged
}

SEC(".struct_ops.link")
struct hid_bpf_ops qam_ops = {
	.hid_device_event = (void *)qam_event,
};

char _license[] SEC("license") = "GPL";
