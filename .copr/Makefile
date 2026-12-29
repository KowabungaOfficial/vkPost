# COPR builds vkPost from this repository with the "make srpm" method (a package of Source Type SCM, with
# "Build SRPM with: make srpm"): it runs "make -f .copr/Makefile srpm outdir=..." and builds the source rpm it gets
# in each chroot of the project (Fedora and openSUSE, x86_64 and i386 for 32-bit games).
TOP := $(abspath $(dir $(lastword $(MAKEFILE_LIST)))/..)
outdir ?= $(TOP)/packages

.PHONY: srpm
srpm:
	dnf -y install git rpm-build tar gzip sed
	git config --global --add safe.directory '*'
	$(TOP)/packaging/rpm/build-srpm.sh $(outdir)
