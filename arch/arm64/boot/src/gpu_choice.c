/* Part of the loader (included by loader.c, not compiled alone): b2l_gpu=native in the boot arguments, and Volume Down makes it panvk. */
/*
 * The Samsung S10 has two Metal drivers in its image: "native" and "panvk" (Metal over Mesa's Vulkan). With
 * b2l_gpu=native among the boot arguments the loader waits GPU_CHOICE_MS for Volume Down, says what it took, and starts.
 * The firmware's keypad driver gives the key (scan code DOWN, repeated while held). No keyboard, no key, a read that
 * fails: native.
 */
#define GPU_CHOICE_MS   2000
#define GPU_CHOICE_STEP 50

static int starts_with(const char *s, const char *prefix);      /* usb.c */

/* "b2l_gpu=native" in LINE made "b2l_gpu=panvk ", in place (WRITE 0: only looked for); 0 when LINE does not have it */
static int
gpu_line_panvk(char *line, int write)
{
	for (char *c = line; *c; c++) {
		if (starts_with(c, "b2l_gpu=native") && (c == line || c[-1] == ' ') && (c[14] == 0 || c[14] == ' ')) {
			if (write) {
				memcpy(c + 8, "panvk ", 6);
			}
			return 1;
		}
	}
	return 0;
}

static void
gpu_choice(char *line)
{
	efi_text_input *in = ST->con_in;
	int panvk = 0;

	if (!gpu_line_panvk(line, 0)) {
		return;
	}
	print("GPU driver: native. Press Volume Down now for PanVK.\n");
	for (unsigned ms = 0; in != NULL && !panvk && ms < GPU_CHOICE_MS; ms += GPU_CHOICE_STEP) {
		efi_input_key key = { 0, 0 };

		/* (every key waiting, so that another one held or pressed before does not hide it) */
		for (unsigned n = 0; n < 32 && !panvk && !EFI_ERROR(in->read_key_stroke(in, &key)); n++) {
			panvk = key.scan_code == EFI_SCAN_DOWN;
		}
		BS->stall(GPU_CHOICE_STEP * 1000);
	}
	if (panvk) {
		gpu_line_panvk(line, 1);
	}
	print("GPU driver: %s\n", panvk ? "PanVK (Volume Down)" : "native");
}
