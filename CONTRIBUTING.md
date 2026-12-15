# Contributing

Read [A Hitchhiker's Guide to Reverse Engineering](docs/hitchhikers-guide.md)
before anything else. It describes how this driver is made: the stock
driver is captured on a board and run again in QEMU, and b43-next is
compared with it operation by operation.

Where to start depends on what you have.

- A board, and no code to write: steps 1 and 2 of the guide. A capture of
  the stock driver, checked and added to
  [b43-next-traces](https://github.com/aleferri/b43-next-traces), is a
  contribution by itself.
- A change to the driver: step 7 for how it is derived and tested, step 9
  for what the commits and the pull request contain.
- A new chip or PHY family: the guide from the start.

What is open is in the family todos in `docs/` and in
[`docs/driver-status.md`](docs/driver-status.md).
