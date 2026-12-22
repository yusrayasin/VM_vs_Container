# VM vs Container Study — OS Semester Project (Group 14)

Bahria University Islamabad • BSCS Semester 5 • Operating Systems  
Instructor: Madam Sabira Ferox • Due: 22 December 2026

A C11 simulation and live Linux measurement tool comparing Virtual Machines and Containers, with a Python 3 stdlib web dashboard.

## Build & Run (Ubuntu / WSL2)
```bash
make              # compile build/vmvc
make test         # run C + ASan + Python e2e tests (14 C tests/89 checks + 9 Python tests)
make run          # start web visualizer at http://127.0.0.1:8000
make cli          # run scripted command session
make bench        # print fork+exec and unshare benchmark results
make clean
