# Windows Subsystem For Linux

In Windows start Docker Desktop

To have the development board visible in Power Shell as and adminstrator
run `.\attach_esp32_wsl.ps1`.
You may have to change the security policies.

`PS C:\Users\Owner> Set-ExecutionPolicy -ExecutionPolicy RemoteSigned -Scope CurrentUser`

Use Ubuntu as the host system.  Run `dev.py up`, and
`dev.py ssh`, and the other commands from Ubuntu.
`dev.py clion-archive` requires the tarball to be in ~/Downloads
as normal.  You may have to copy it over from Windows.

