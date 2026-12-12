################################################################################
#
# innoextract
#
################################################################################

# Upstream master of 2025-02-06 ("1.10-dev": Inno Setup 6.1 to 6.4, though its banner still says
# 6.3.3); the last release, 1.9, stops at 6.0.5
INNOEXTRACT_VERSION = 6e9e34ed0876014fdb46e684103ef8c3605e382e
INNOEXTRACT_SITE = $(call github,dscharrer,innoextract,$(INNOEXTRACT_VERSION))
INNOEXTRACT_LICENSE = Zlib
INNOEXTRACT_LICENSE_FILES = LICENSE
INNOEXTRACT_DEPENDENCIES = boost xz

# Keep Buildroot's toolchain flags: with its optimization flags on, upstream turns on -flto and
# picks mold or lld when it finds them
INNOEXTRACT_CONF_OPTS = \
	-DUSE_LZMA=ON \
	-DSET_OPTIMIZATION_FLAGS=OFF \
	-DUSE_LTO=OFF \
	-DUSE_LD=default

$(eval $(cmake-package))
