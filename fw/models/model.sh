# Select and load a stick model. Sourced with FW (the repo's fw/) set.
# MODEL names a directory of fw/models; the default is in fw/models/default.
# Sets MODEL, MODEL_DIR and what the model's model.conf sets; exits for an
# unknown model.
# shellcheck shell=sh disable=SC2034,SC2154 # used by, and FW set by, the sourcing script

MODEL=${MODEL-$(cat "$FW/models/default")}
MODEL_DIR=
for _m in "$FW"/models/*/model.conf; do
	_m=${_m%/model.conf}
	[ "${_m##*/}" != "$MODEL" ] || MODEL_DIR=$_m
done
if [ -z "$MODEL_DIR" ]; then
	echo "unknown MODEL '$MODEL'; known models:" >&2
	for _m in "$FW"/models/*/model.conf; do _m=${_m%/model.conf}; echo "  ${_m##*/}" >&2; done
	exit 2
fi
# shellcheck source=/dev/null # the model picked at run time
. "$MODEL_DIR/model.conf"

# The debug image's /etc/odi/debug.sh: fw/image/debug's, which names the
# 2IY3's port of br0, with this model's.
model_debug_sh() {
	sed -e "s,/class/net/eth0\.2/,/class/net/$MODEL_LAN_DEV/," -e "s/ eth0\.2 brport=/ $MODEL_LAN_DEV brport=/" \
		"$FW/image/debug/etc/odi/debug.sh"
}
