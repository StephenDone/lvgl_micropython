# Frozen into the firmware by build.sh (make.py FROZEN_MANIFEST=...), next to
# lvgl_micropython's own frozen drivers. A file of the same name on the
# board's filesystem is imported instead, so a copy there overrides it.
module('guition_jc4880p443c.py')
