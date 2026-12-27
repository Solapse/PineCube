// SPDX-License-Identifier: GPL-2.0
/*
 * cam264: encode the PineCube's camera, or a test pattern, to H.264 with the
 * video engine. Camera frames go to the encoder as DMABUFs, so the CPU never
 * copies them.
 *
 *   cam264 [-p] [-n frames] [-r fps] [-w width] [-h height] [-q qp] [-g gop] out.h264
 *
 * -p encodes a moving test pattern instead of the camera.
 *
 *   cam264 -s port [-b kbit/s] [-R] [-a volume] [options above]
 *
 * -s serves the video live as rtsp://address:port/ until it is stopped. If the
 *    environment has CAM264_AUTH=user:password, viewers must give those.
 * -b is the most the stream should use on average; quality drops to stay below.
 * -R turns the picture upside down.
 * -a adds sound from the microphone, at volume 1 to 10. 0 is no sound.
 *
 * -B measures the encoder alone: test pictures that are drawn once, as fast as
 *    the encoder takes them.
 * -N sets the number of buffers (2 to 4). Fewer need less memory. The default is
 *    3 for pictures above 1280x720, and 4 for others.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>
#include <linux/media-bus-format.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>
#include "rtsp.h"
#include "sound.h"

#define NBUF 4		/* most buffers of each kind */
#define CODED_MIN (512 * 1024)
#define WARM_UP 10	/* camera frames before the picture is exposed properly */
#define MAX_QP 40

#define OUT V4L2_BUF_TYPE_VIDEO_OUTPUT
#define CAP V4L2_BUF_TYPE_VIDEO_CAPTURE

static unsigned int width = 1280, height = 720, buffers;
static char **arguments;	/* set when a smaller picture may help */
static volatile sig_atomic_t stopped;

static void on_signal(int sig)
{
	(void)sig;
	stopped = 1;
}

/* The video memory that is free, in kB */
static long free_memory(void)
{
	FILE *f = fopen("/proc/meminfo", "r");
	char line[128];
	long kb = -1;

	while (f && fgets(line, sizeof(line), f))
		if (sscanf(line, "CmaFree: %ld", &kb) == 1)
			break;
	if (f)
		fclose(f);
	return kb;
}

/*
 * Large pictures can fail to get memory, even when they fit at other times. A
 * smaller live picture is better than none, so start again with that. Closing
 * the devices gives back what we have.
 */
static void out_of_memory(const char *what)
{
	char *args[64];
	int fd, n = 0;

	if (!arguments || width <= 1280)
		return;
	fprintf(stderr, "note: not enough video memory for %ux%u (%s, %ld kB free), using 1280x720 instead\n",
		width, height, what, free_memory());
	while (arguments[n] && n < 59) {
		args[n] = arguments[n];
		n++;
	}
	args[n++] = "-w";
	args[n++] = "1280";
	args[n++] = "-h";
	args[n++] = "720";
	args[n] = NULL;
	for (fd = 3; fd < 256; fd++)
		close(fd);
	execv("/proc/self/exe", args);
	perror("start again");
}

static void die(const char *what)
{
	int err = errno;

	if (err == ENOMEM)
		out_of_memory(what);
	errno = err;
	fprintf(stderr, "FAILED: %s: %s\n", what, strerror(errno));
	exit(1);
}

static void quit(const char *what)
{
	fprintf(stderr, "FAILED: %s\n", what);
	exit(1);
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int ret;

	do {
		ret = ioctl(fd, req, arg);
	} while (ret < 0 && errno == EINTR);
	return ret;
}

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static int has_format(int fd, int type, uint32_t fourcc)
{
	struct v4l2_fmtdesc d = { .type = type };

	for (d.index = 0; !xioctl(fd, VIDIOC_ENUM_FMT, &d); d.index++)
		if (d.pixelformat == fourcc)
			return 1;
	return 0;
}

/* Find a video node by driver name and by what it takes in and gives out. */
static int open_video(const char *driver, uint32_t in, uint32_t out)
{
	char path[32];
	int i, fd;

	for (i = 0; i < 64; i++) {
		struct v4l2_capability cap = { 0 };

		snprintf(path, sizeof(path), "/dev/video%d", i);
		fd = open(path, O_RDWR | O_NONBLOCK);
		if (fd < 0)
			continue;
		if (!xioctl(fd, VIDIOC_QUERYCAP, &cap) &&
		    !strcmp((char *)cap.driver, driver) &&
		    (!in || has_format(fd, OUT, in)) && has_format(fd, CAP, out)) {
			printf("%s: %s (%s)\n", path, cap.card, cap.driver);
			return fd;
		}
		close(fd);
	}
	return -1;
}

static int open_subdev(const char *prefix)
{
	char path[80], name[64];
	int i;

	for (i = 0; i < 32; i++) {
		FILE *f;

		snprintf(path, sizeof(path), "/sys/class/video4linux/v4l-subdev%d/name", i);
		f = fopen(path, "r");
		if (!f)
			continue;
		name[0] = 0;
		if (fgets(name, sizeof(name), f))
			name[strcspn(name, "\n")] = 0;
		fclose(f);
		if (strncmp(name, prefix, strlen(prefix)))
			continue;
		snprintf(path, sizeof(path), "/dev/v4l-subdev%d", i);
		printf("%s: %s\n", path, name);
		return open(path, O_RDWR);
	}
	errno = ENODEV;
	return -1;
}

static void set_pad(int fd, const char *what)
{
	struct v4l2_subdev_format f = {
		.which = V4L2_SUBDEV_FORMAT_ACTIVE,
		.format = { .width = width, .height = height,
			    .code = MEDIA_BUS_FMT_UYVY8_2X8,
			    .field = V4L2_FIELD_NONE,
			    .colorspace = V4L2_COLORSPACE_SRGB },
	};

	if (xioctl(fd, VIDIOC_SUBDEV_S_FMT, &f))
		die(what);
	if (f.format.width != width || f.format.height != height ||
	    f.format.code != MEDIA_BUS_FMT_UYVY8_2X8) {
		fprintf(stderr, "FAILED: %s gives %ux%u, bus format 0x%x\n", what,
			f.format.width, f.format.height, f.format.code);
		exit(1);
	}
}

static void set_ctrl(int fd, uint32_t id, int value, const char *what)
{
	struct v4l2_control c = { .id = id, .value = value };

	if (xioctl(fd, VIDIOC_S_CTRL, &c))
		fprintf(stderr, "note: could not set %s: %s\n", what, strerror(errno));
}

static unsigned int reqbufs(int fd, int type, int memory, const char *what)
{
	struct v4l2_requestbuffers r = { .count = buffers, .type = type, .memory = memory };

	if (xioctl(fd, VIDIOC_REQBUFS, &r))
		die(what);
	if (r.count < 2)
		out_of_memory(what);
	if (r.count < 2)
		quit("the kernel gave fewer than 2 buffers (out of CMA memory?)");
	return r.count > NBUF ? NBUF : r.count;
}

static void *map(int fd, int type, int index, size_t *len)
{
	struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = index };
	void *p;

	if (xioctl(fd, VIDIOC_QUERYBUF, &b))
		die("QUERYBUF");
	p = mmap(NULL, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
	if (p == MAP_FAILED)
		die("mmap");
	*len = b.length;
	return p;
}

static void stream(int fd, int type, int on, const char *what)
{
	if (xioctl(fd, on ? VIDIOC_STREAMON : VIDIOC_STREAMOFF, &type))
		die(what);
}

/* Colour gradients that drift, with a block that moves over them. */
static void pattern(uint8_t *p, unsigned int stride, unsigned int lines, unsigned int n)
{
	unsigned int bx = (n * 8) % (width - 64), by = (n * 4) % (height - 64);
	uint8_t *c = p + stride * lines;
	unsigned int x, y;

	for (y = 0; y < lines; y++)
		for (x = 0; x < stride; x++)
			p[y * stride + x] = 16 + (x + y + n * 2) % 220;
	for (y = by; y < by + 64; y++)
		memset(p + y * stride + bx, 235, 64);
	for (y = 0; y < lines / 2; y++)
		for (x = 0; x < stride; x += 2) {
			c[y * stride + x] = 64 + (x / 8 + n) % 128;
			c[y * stride + x + 1] = 64 + (y / 4 + n) % 128;
		}
}

/* Whether the encoder takes pictures of exactly this size */
static int set_input_size(int enc)
{
	struct v4l2_format f = { .type = OUT };

	f.fmt.pix.width = width;
	f.fmt.pix.height = height;
	f.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
	f.fmt.pix.bytesperline = width;
	f.fmt.pix.field = V4L2_FIELD_NONE;
	if (xioctl(enc, VIDIOC_S_FMT, &f))
		die("set encoder input format");
	return f.fmt.pix.width == width && f.fmt.pix.height == height &&
	       f.fmt.pix.bytesperline == width;
}

static void count_nals(const uint8_t *p, size_t len, unsigned int *nal)
{
	size_t i;

	for (i = 0; i + 3 < len; i++)
		if (!p[i] && !p[i + 1] && p[i + 2] == 1)
			nal[p[i + 3] & 31]++;
}

int main(int argc, char **argv)
{
	unsigned int frames = 150, fps = 15, gop = 30, qp = 28, port = 0, kbps = 0;
	unsigned int nout, ncoded, ncam = 0, i, sent = 0, done = 0, bad = 0;
	unsigned int nal[32] = { 0 };
	int use_pattern = 0, opt, cam = -1, enc, old_driver, upside_down = 0, last_in = -1;
	unsigned int mbs, skip = WARM_UP, since_key = 0, cur_qp, window = 0, window_bytes = 0;
	int need_key = 0, bench = 0, volume = 0, mic = -1;
	size_t raw_len[NBUF], coded_len[NBUF], total = 0;
	void *raw[NBUF] = { 0 }, *coded[NBUF];
	int dmabuf[NBUF], is_free[NBUF] = { 0 };
	double start, first = 0, last = 0, t_sent[NBUF] = { 0 }, t_cam[NBUF] = { 0 }, lat_sum = 0, lat_max = 0;
	struct v4l2_format f;
	struct v4l2_streamparm parm = { .type = OUT };
	struct v4l2_encoder_cmd cmd = { .cmd = V4L2_ENC_CMD_STOP };
	struct rusage ru0, ru1;
	double cpu;
	FILE *out = NULL;

	while ((opt = getopt(argc, argv, "pn:r:w:h:q:g:s:b:RBN:a:")) != -1)
		switch (opt) {
		case 'p': use_pattern = 1; break;
		case 'n': frames = atoi(optarg); break;
		case 'r': fps = atoi(optarg); break;
		case 'w': width = atoi(optarg); break;
		case 'h': height = atoi(optarg); break;
		case 'q': qp = atoi(optarg); break;
		case 'g': gop = atoi(optarg); break;
		case 's': port = atoi(optarg); break;
		case 'b': kbps = atoi(optarg); break;
		case 'R': upside_down = 1; break;
		case 'B': bench = use_pattern = 1; break;
		case 'N': buffers = atoi(optarg); break;
		case 'a': volume = atoi(optarg); break;
		default: return 2;
		}
	if (optind + !port != argc || !frames || !fps || !gop || qp > 51 || port > 65530) {
		fprintf(stderr, "usage: %s [-p] [-n frames] [-r fps] [-w width] [-h height] [-q qp] [-g gop] [-b kbit/s] [-R] [-B] [-N buffers] out.h264 | -s port [-a volume]\n", argv[0]);
		return 2;
	}
	if (width % 16 || height % 2 || width < 128 || height < 128)
		quit("the width must be a multiple of 16, and the height an even number");
	if (volume < 0 || volume > SOUND_MAX_VOLUME)
		quit("the volume must be 0 to 10");
	if (!buffers)
		buffers = width * height > 1280 * 720 ? 3 : NBUF;
	if (buffers < 2 || buffers > NBUF)
		quit("the number of buffers must be 2 to 4");

	setvbuf(stdout, NULL, _IOLBF, 0);

	/* Encoder formats */
	enc = open_video("cedrus", V4L2_PIX_FMT_NV12, V4L2_PIX_FMT_H264);
	if (enc < 0)
		quit("no H.264 encoder found (is the encoder driver in this kernel?)");
	if (!set_input_size(enc) && port && height % 16) {
		/* A smaller live picture is better than none. */
		fprintf(stderr, "note: %ux%u needs the updated encoder driver, using 1280x720 instead\n",
			width, height);
		width = 1280;
		height = 720;
	}
	if (!set_input_size(enc))
		quit(height % 16 ? "this height needs the updated encoder driver" :
				   "the encoder changed the picture size");
	f = (struct v4l2_format){ .type = CAP };
	f.fmt.pix.width = width;
	f.fmt.pix.height = height;
	f.fmt.pix.pixelformat = V4L2_PIX_FMT_H264;
	f.fmt.pix.sizeimage = width * height * 3 / 8 > CODED_MIN ? width * height * 3 / 8 : CODED_MIN;
	if (xioctl(enc, VIDIOC_S_FMT, &f))
		die("set encoder output format");

	/*
	 * Drivers without the encoder commands also write the frame rate into the
	 * stream upside down, so give those the inverse.
	 */
	old_driver = xioctl(enc, VIDIOC_TRY_ENCODER_CMD, &cmd) && errno == ENOTTY;
	parm.parm.output.timeperframe.numerator = old_driver ? fps : 1;
	parm.parm.output.timeperframe.denominator = old_driver ? 1 : fps;
	if (xioctl(enc, VIDIOC_S_PARM, &parm))
		fprintf(stderr, "note: could not set the frame rate: %s\n", strerror(errno));
	set_ctrl(enc, V4L2_CID_MPEG_VIDEO_GOP_SIZE, gop, "GOP size");
	/* Decoders use the level to decide whether they can play the stream. */
	mbs = width / 16 * (height / 16);
	set_ctrl(enc, V4L2_CID_MPEG_VIDEO_H264_LEVEL,
		 mbs <= 3600 && mbs * fps <= 108000 ? V4L2_MPEG_VIDEO_H264_LEVEL_3_1 :
		 mbs <= 8192 && mbs * fps <= 245760 ? V4L2_MPEG_VIDEO_H264_LEVEL_4_0 :
						      V4L2_MPEG_VIDEO_H264_LEVEL_5_1, "level");
	if (qp > MAX_QP)
		set_ctrl(enc, V4L2_CID_MPEG_VIDEO_H264_MAX_QP, qp, "highest QP");
	cur_qp = qp;
	set_ctrl(enc, V4L2_CID_MPEG_VIDEO_H264_I_FRAME_QP, qp, "I frame QP");
	set_ctrl(enc, V4L2_CID_MPEG_VIDEO_H264_P_FRAME_QP, qp, "P frame QP");
	set_ctrl(enc, V4L2_CID_MPEG_VIDEO_PREPEND_SPSPPS_TO_IDR, 1, "repeated headers");

	if (port) {
		struct sigaction sa = { .sa_handler = on_signal };
		const char *auth = getenv("CAM264_AUTH");

		arguments = argv;
		sigaction(SIGINT, &sa, NULL);
		sigaction(SIGTERM, &sa, NULL);
		if (rtsp_open(port, auth && *auth ? auth : NULL, fps))
			die("start the network server");
		if (volume) {
			mic = sound_open(-1, volume);
			if (mic < 0)
				fprintf(stderr, "note: no microphone, so the video has no sound\n");
			rtsp_has_audio(mic >= 0);
		}
	}

	/* Camera */
	if (!use_pattern) {
		struct v4l2_subdev_frame_interval fi = {
			.interval = { .numerator = 1, .denominator = fps } };
		int sensor, bridge;

		cam = open_video("sun6i-csi", 0, V4L2_PIX_FMT_NV12);
		if (cam < 0)
			quit("no camera interface found");
		sensor = open_subdev("ov5640");
		if (sensor < 0)
			die("open the ov5640 camera sensor");
		bridge = open_subdev("sun6i-csi-bridge");
		if (bridge < 0)
			die("open the camera bridge");
		set_pad(sensor, "camera sensor");
		if (xioctl(sensor, VIDIOC_SUBDEV_S_FRAME_INTERVAL, &fi))
			fprintf(stderr, "note: could not set the camera to %u fps: %s\n",
				fps, strerror(errno));
		if (upside_down) {
			set_ctrl(sensor, V4L2_CID_HFLIP, 1, "horizontal flip");
			set_ctrl(sensor, V4L2_CID_VFLIP, 1, "vertical flip");
		}
		set_pad(bridge, "camera bridge");
		close(bridge);
		close(sensor);

		f = (struct v4l2_format){ .type = CAP };
		f.fmt.pix.width = width;
		f.fmt.pix.height = height;
		f.fmt.pix.pixelformat = V4L2_PIX_FMT_NV12;
		f.fmt.pix.field = V4L2_FIELD_NONE;
		if (xioctl(cam, VIDIOC_S_FMT, &f))
			die("set camera format");
		if (f.fmt.pix.width != width || f.fmt.pix.height != height)
			quit("the camera changed the picture size");
		ncam = reqbufs(cam, CAP, V4L2_MEMORY_MMAP, "camera buffers");
	}

	/* Encoder buffers */
	nout = reqbufs(enc, OUT, use_pattern ? V4L2_MEMORY_MMAP : V4L2_MEMORY_DMABUF,
		       "encoder input buffers");
	if (!use_pattern && nout < ncam)
		quit("fewer encoder buffers than camera buffers");
	ncoded = reqbufs(enc, CAP, V4L2_MEMORY_MMAP, "encoder output buffers");
	for (i = 0; i < ncoded; i++) {
		struct v4l2_buffer b = { .type = CAP, .memory = V4L2_MEMORY_MMAP, .index = i };

		coded[i] = map(enc, CAP, i, &coded_len[i]);
		if (xioctl(enc, VIDIOC_QBUF, &b))
			die("queue encoder output buffer");
	}
	if (use_pattern) {
		for (i = 0; i < nout; i++) {
			raw[i] = map(enc, OUT, i, &raw_len[i]);
			is_free[i] = 1;
		}
	} else {
		for (i = 0; i < ncam; i++) {
			struct v4l2_exportbuffer e = { .type = CAP, .index = i, .flags = O_CLOEXEC | O_RDWR };
			struct v4l2_buffer b = { .type = CAP, .memory = V4L2_MEMORY_MMAP, .index = i };

			if (xioctl(cam, VIDIOC_EXPBUF, &e))
				die("export camera buffer");
			dmabuf[i] = e.fd;
			if (xioctl(cam, VIDIOC_QBUF, &b))
				die("queue camera buffer");
		}
	}

	if (!port) {
		out = fopen(argv[optind], "wb");
		if (!out)
			die(argv[optind]);
	}

	stream(enc, CAP, 1, "start encoder output");
	stream(enc, OUT, 1, "start encoder input");
	if (!use_pattern)
		stream(cam, CAP, 1, "start camera");
	if (port)
		printf("streaming on port %u, %ux%u, %u fps, %s, %s\n", port, width, height, fps,
		       use_pattern ? "test pattern" : "camera", mic >= 0 ? "with sound" : "no sound");
	else
		printf("encoding %u frames, %ux%u, %s\n", frames, width, height,
		       use_pattern ? "test pattern" : "camera");

	arguments = NULL;
	printf("%u buffers, %ld kB of video memory left\n", buffers, free_memory());

	getrusage(RUSAGE_SELF, &ru0);
	start = now();
	while (!stopped && (port || done < frames)) {
		struct pollfd p[3 + RTSP_MAX_POLL] = {
			{ .fd = enc, .events = POLLIN | POLLOUT },
			{ .fd = cam, .events = POLLIN },
			{ .fd = mic, .events = POLLIN } };
		unsigned int npoll = 3;
		struct v4l2_buffer b;

		/*
		 * The next test pattern frame, if a buffer is free. Older drivers keep
		 * the reference picture with the input buffer, so the same buffer twice
		 * in a row would overwrite the reference while the encoder reads it.
		 */
		i = (last_in + 1) % nout;
		if (use_pattern && (port ? now() - start >= (double)sent / fps : sent < frames) &&
		    is_free[i]) {
			is_free[i] = 0;
			last_in = i;
			if (!bench || sent < nout)
				pattern(raw[i], width, height, sent);
			b = (struct v4l2_buffer){ .type = OUT, .memory = V4L2_MEMORY_MMAP,
						  .index = i, .bytesused = width * height * 3 / 2,
						  .field = V4L2_FIELD_NONE };
			b.timestamp.tv_usec = i;
			if (xioctl(enc, VIDIOC_QBUF, &b))
				die("queue frame to the encoder");
			t_sent[i] = t_cam[i] = now();
			sent++;
		}

		/* Not every state gives a poll event, so don't wait long on one. */
		if (port)
			npoll += rtsp_poll(p + npoll);
		if (poll(p, npoll, 20) < 0 && errno != EINTR)
			die("poll");
		if (port) {
			rtsp_service();
			if (mic >= 0 && sound_service()) {
				fprintf(stderr, "note: the microphone stopped, the video goes on without sound\n");
				mic = -1;
				rtsp_has_audio(0);
			}
			need_key |= rtsp_wants_key();
			/* Two key frames in a row would look like one to a decoder. */
			if (need_key && since_key >= 4) {
				set_ctrl(enc, V4L2_CID_MPEG_VIDEO_FORCE_KEY_FRAME, 1, "key frame");
				need_key = 0;
				since_key = 0;
			}
		}

		/* Camera frame: hand the same memory to the encoder */
		if (!use_pattern) {
			b = (struct v4l2_buffer){ .type = CAP, .memory = V4L2_MEMORY_MMAP };
			if (!xioctl(cam, VIDIOC_DQBUF, &b)) {
				i = b.index;
				if (skip) {
					skip--;
					b.flags |= V4L2_BUF_FLAG_ERROR;
				}
				if ((port || sent < frames) && i != (unsigned int)last_in &&
				    !(b.flags & V4L2_BUF_FLAG_ERROR)) {
					uint32_t len = b.length;

					t_cam[i] = b.timestamp.tv_sec + b.timestamp.tv_usec / 1e6;
					last_in = i;
					b = (struct v4l2_buffer){ .type = OUT, .memory = V4L2_MEMORY_DMABUF,
								  .index = i, .length = len,
								  .bytesused = width * height * 3 / 2,
								  .field = V4L2_FIELD_NONE };
					b.m.fd = dmabuf[i];
					b.timestamp.tv_usec = i;
					if (xioctl(enc, VIDIOC_QBUF, &b))
						die("queue camera frame to the encoder");
					t_sent[i] = now();
					sent++;
				} else {
					b = (struct v4l2_buffer){ .type = CAP, .memory = V4L2_MEMORY_MMAP, .index = i };
					if (xioctl(cam, VIDIOC_QBUF, &b))
						die("requeue camera buffer");
				}
			} else if (errno != EAGAIN) {
				die("get camera frame");
			}
		}

		/* The encoder is done with a frame */
		b = (struct v4l2_buffer){ .type = OUT,
			.memory = use_pattern ? V4L2_MEMORY_MMAP : V4L2_MEMORY_DMABUF };
		if (!xioctl(enc, VIDIOC_DQBUF, &b)) {
			i = b.index;
			if (use_pattern) {
				is_free[i] = 1;
			} else {
				b = (struct v4l2_buffer){ .type = CAP, .memory = V4L2_MEMORY_MMAP, .index = i };
				if (xioctl(cam, VIDIOC_QBUF, &b))
					die("requeue camera buffer");
			}
		} else if (errno != EAGAIN) {
			die("get frame back from the encoder");
		}

		/* A coded frame */
		b = (struct v4l2_buffer){ .type = CAP, .memory = V4L2_MEMORY_MMAP };
		if (!xioctl(enc, VIDIOC_DQBUF, &b)) {
			double lat;

			last = now();
			if (!done)
				first = last;
			i = b.timestamp.tv_usec % NBUF;
			lat = last - t_sent[i];
			lat_sum += lat;
			if (lat > lat_max)
				lat_max = lat;
			if ((b.flags & V4L2_BUF_FLAG_ERROR) || !b.bytesused) {
				if (!bad++)
					fprintf(stderr, "note: the encoder reported an error on frame %u\n", done);
			} else {
				since_key++;
				if (port) {
					if (rtsp_frame(coded[b.index], b.bytesused, t_cam[i]))
						since_key = 0;
				} else {
					count_nals(coded[b.index], b.bytesused, nal);
					if (fwrite(coded[b.index], 1, b.bytesused, out) != b.bytesused)
						die("write output file");
				}
				total += b.bytesused;
				window_bytes += b.bytesused;
			}
			/* The encoder has no rate control: adjust the QP once a second. */
			if (kbps && ++window >= fps) {
				unsigned int rate = window_bytes / 125, old = cur_qp;

				if (rate > kbps && cur_qp < MAX_QP)
					cur_qp += rate > kbps * 3 / 2 && cur_qp + 3 <= MAX_QP ? 3 : 1;
				else if (rate < kbps * 3 / 4 && cur_qp > qp)
					cur_qp--;
				if (cur_qp != old) {
					set_ctrl(enc, V4L2_CID_MPEG_VIDEO_H264_I_FRAME_QP, cur_qp, "I frame QP");
					set_ctrl(enc, V4L2_CID_MPEG_VIDEO_H264_P_FRAME_QP, cur_qp, "P frame QP");
				}
				window = window_bytes = 0;
			}
			done++;
			if (xioctl(enc, VIDIOC_QBUF, &b))
				die("requeue encoder output buffer");
			if (bad >= 3 && bad == done)
				break;
		} else if (errno != EAGAIN) {
			die("get coded frame");
		}

		if (now() - (done ? last : start) > 10) {
			fprintf(stderr, "FAILED: nothing encoded for 10 s (%u frames in, %u out)\n", sent, done);
			if (port)
				return 1;
			break;
		}
	}
	getrusage(RUSAGE_SELF, &ru1);
	if (out && fclose(out))
		die("close output file");
	if (!use_pattern)
		stream(cam, CAP, 0, "stop camera");
	stream(enc, OUT, 0, "stop encoder input");
	stream(enc, CAP, 0, "stop encoder output");

	if (port) {
		printf("stopped after %u frames\n", done);
		return bad == done;
	}

	cpu = (ru1.ru_utime.tv_sec - ru0.ru_utime.tv_sec) + (ru1.ru_stime.tv_sec - ru0.ru_stime.tv_sec) +
	      (ru1.ru_utime.tv_usec - ru0.ru_utime.tv_usec + ru1.ru_stime.tv_usec - ru0.ru_stime.tv_usec) / 1e6;
	printf("frames: %u encoded, %u failed; stream: %u SPS, %u PPS, %u key, %u P\n",
	       done - bad, bad, nal[7], nal[8], nal[5], nal[1]);
	if (done > 1 && last > first)
		printf("rate: %.1f fps, %.0f kbit/s at %u fps; encoder wait: %.1f ms average, %.1f ms worst; CPU: %.0f%%\n",
		       (done - 1) / (last - first), total * 8.0 / done * fps / 1000, fps,
		       lat_sum / done * 1000, lat_max * 1000, cpu / (last - start) * 100);
	if (done < frames || bad || nal[5] + nal[1] < frames) {
		printf("RESULT: FAILED\n");
		return 1;
	}
	printf("RESULT: OK\n");
	return 0;
}
