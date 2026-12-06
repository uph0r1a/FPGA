# Shortcuts. Everything here just calls the scripts, so you can use either.
#   make          build all C++ programs (same as ./build_cpp.sh)
#   make test     the quick tests (about 45 s)
#   make quick    quick tests + the keyboard end-to-end test on the virtual board (about 1.5 min)
#   make full     everything, including replays and the real-time end-to-end tests (about 5 min)
#   make demo     virtual board + web page + sender (laptop camera; or: make demo MODE=video / MODE=fake / MODE=modes)
#   make help     this list
#   make clean    delete everything that was built or generated
MODE ?= camera

.PHONY: all test quick full demo clean help
help:
	@sed -n '2,8p' Makefile | sed 's/^# \{0,1\}//'
all:
	./build_cpp.sh
test:
	./run_tests.sh
quick:
	./run_tests.sh --quick-e2e
full:
	./run_tests.sh --full
demo:
	./run_demo.sh $(MODE)
clean:
	rm -rf build camera/bin camera/build camera/build.log virtual_board/bin virtual_board/build virtual_board/build.log
	rm -f sim/*.vvp sim/*.err sim/*.out sim/*.vcd sim/demo_video.avi
