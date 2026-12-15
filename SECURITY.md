# Security

## What Lagless Lumo can and cannot do

Lagless Lumo never connects to the network. It reads video and sound from capture devices on your
PC, shows them, plays them, and writes one log file next to the exe. So the main ways a bug could
become a security problem are:

- a capture device, real or fake, sending data the app does not handle safely (for example a
  frame size or format that causes a crash or memory corruption), or
- the app being tricked into loading code or writing files somewhere it should not.

If you find something like that, please report it privately as described below.

## Reporting a problem privately

Please **do not** describe a security problem in a public issue, pull request or comment.

Instead, open a new issue titled **"Security contact request"** with no details in it. The
maintainer will reply with a private way to send the details. Once a fix is ready, it will be
released, and the issue will be updated to say what was fixed, with credit to you if you would like
it.

This is a small project run by volunteers, so there is no bug bounty and no guaranteed reply time,
but security reports are always read first.

## Which versions get fixes

Only the newest build from `main` gets fixes. There are no older releases to maintain yet.
