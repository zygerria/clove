#include "net.h"

static const char *sam_port = "7656";
static const char *packet_port = "7655";
static const char *socks_port = "4447";
static const char *tor_port = "9050";
static const char *resolver = "9.9.9.9";
static const char *tunnels = "3";
static const char *call_tunnels = "2";
static const char *stun = "144.76.136.87:3478";
static const int timeout = 120;
const char *notify = "notify-send -a clove clove \"$1\"";
const char *opener = "xdg-open \"$1\"";
const char *player = "command -v ffmpeg && command -v paplay || exit 1; "
    "{ ffmpeg -v quiet -protocol_whitelist file,pipe -i \"$1\" -vn -f s16le -ar 44100 -ac 2 - | "
    "paplay --raw --format=s16le --rate=44100 --channels=2 --client-name=clove-music; } &";
const char *stopper = "pkill -f client-name=clove-[m]usic";
const char *viewer = "t=$(xdg-mime query filetype \"$1\"); case $t in video/*|image/gif|"
    "application/pdf|application/epub+zip|application/vnd.oasis.*|application/vnd.openxml*) ;; "
    "*) exit 1;; esac; [ \"$(xdg-mime query default \"$t\")\" ] || exit 1; "
    "setsid xdg-open \"$1\" &";
const char *windows = "[ \"$1\" ] && exec xprop -id \"$1\" WM_CLASS _NET_WM_PID; "
    "for w in $(xprop -root _NET_CLIENT_LIST | tr -d ,); do case $w in 0x*) "
    "n=$(xprop -id $w _NET_WM_NAME WM_NAME | sed -n 's/^[^=]*= \"\\(.*\\)\"$/\\1/p' | head -n 1); "
    "echo \"$w ${n:-no name}\";; esac; done";
const char *recorder = "size=$2; rate=$3; case $1 in part) set -- -select_region 1;; "
    "0x*) set -- -window_id \"$1\";; *) set --;; esac; "
    "exec ffmpeg -v quiet -nostdin -f x11grab -framerate \"$rate\" \"$@\" -i \"$DISPLAY\" "
    "-vf \"$size,format=yuv420p\" -fps_mode passthrough -flush_packets 1 -f yuv4mpegpipe -";
const char *packer = "exec ffmpeg -v quiet -nostdin -f rawvideo -pix_fmt yuv420p -s \"$1\" "
    "-framerate \"${3% *}\" -i - -vf \"scale=$2:flags=bilinear\" -c:v libvpx -deadline realtime -cpu-used 8 -lag-in-frames 0 "
    "-screen-content-mode 1 -threads 2 -b:v \"${3#* }\" -g 99999 -max-intra-rate 600 -fps_mode passthrough "
    "-flush_packets 1 -f ivf -";
const char *unpacker = "exec ffmpeg -v quiet -nostdin -protocol_whitelist pipe,fd -probesize 32 "
    "-analyzeduration 0 -max_pixels 4000000 -threads 1 -c:v vp8 -f ivf -i - "
    "-vf \"scale=$1:flags=bilinear\" -pix_fmt yuv420p -fps_mode passthrough -flush_packets 1 -f rawvideo -";
const char *monitor = "exec mpv --no-config --terminal=no --load-scripts=no --ytdl=no "
    "--audio=no --osc=no --profile=low-latency --untimed --cache=no --gpu-shader-cache=no "
    "--icc-cache=no --autofit-larger=95%x95% --keepaspect-window=no --demuxer=+lavf "
    "--demuxer-lavf-format=yuv4mpegpipe --title=\"$1's screen\" -";
const struct kind kinds[] = {
	{ "text", "txt md log csv json xml yaml toml ini conf c h rs py lua js css sh", NULL,
	    "shown here, nothing else runs" },
	{ "picture", "png jpg jpeg webp", NULL, "shown here, nothing else runs" },
	{ "music", "mp3 flac ogg opus wav m4a", &player, "plays in the background, /stop ends it" },
	{ "video", "mp4 mkv webm mov avi gif", &viewer, "opens in your video program" },
	{ "pdf", "pdf", &viewer, "opens in your pdf program" },
	{ "document", "odt ods odp docx xlsx pptx epub", &viewer,
	    "opens in another program, which may go online with your ip" },
	{ "other", "", NULL, "only saved, clove opens no programs or unknown files" },
};
const struct tracker trackers[] = {
	{ "", "utm_* mtm_* hsa_* fbclid gclid dclid gbraid wbraid msclkid twclid ttclid yclid "
	    "igshid igsh mc_eid mc_cid _hsenc _hsmi mkt_tok vero_id oly_enc_id oly_anon_id "
	    "srsltid ref_src epik" },
	{ "youtube.com", "si pp feature" },
	{ "youtu.be", "si pp feature" },
	{ "spotify.com", "si" },
	{ "x.com", "s t" },
	{ "twitter.com", "s t" },
	{ "tiktok.com", "_r _t" },
	{ "reddit.com", "share_id" },
	{ NULL, NULL }
};
const char *copier = "t=/proc/self/fd/0; "
    "if [ \"$WAYLAND_DISPLAY\" ] && command -v wl-copy; then "
    "wl-copy -pt text/plain <$t; wl-copy -t text/plain <$t; "
    "else xclip -selection primary $t && xclip -selection clipboard $t; fi";
