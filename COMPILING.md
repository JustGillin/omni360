# Compiling

Sadly, there is extremely little information around creating native Xbox 360 programs. If you are interested in creating or modifying Xbox 360 programs, I would recommend taking a look at [ClementDreptin's ModdingResources](https://github.com/ClementDreptin/ModdingResources/). While it is mainly focussed on developing dashlaunch plugings for modding games, much of the information applies to creating homebrew as well.

## Requirements

* A computer running Windows 7 or higher
* Microsoft Visual Studio 2010
* The official Microsoft Xbox 360 XDK
* An Xbox capable of running homebrew (BadUpdate, ABadAvatar, PeerPressure, JTAG or RGH) preferably with the XBDM plugin

1. Install Visual Studio 2010 and the official XDK
2. Clone this Git Repository
3. From within Visual Studio 2010, open *Omni360.sln*
4. In the solution explorer on the left you should see three projects: AtgFramework, Omni360Guide and XboxTLS. Building XboxTLS (or the whole solution) builds the other two first: XboxTLS links against AtgFramework, and embeds the Omni360Guide plugin inside `Omni360.xex`. If you build them one at a time, build XboxTLS **last**. Omni360Guide uses the `xkelib` headers and library in `InputBridgePlugin/xkelib`, so keep that folder.
5. Once everything has built successfully, navigate to the *Release* folder using file explorer. In this folder you should find *Omni360.xex*. Transfer this to your console and launch it. See `docs/Setup Guide.md` for what else needs to go alongside it.
6. To view the standard output of the Xbox, you will need to use a program on your PC called Xbox Watson. It is quite buggy, but it is what Microsoft provided developers with. To prevent some of the bugs, the program can be run in Windows 7 compatability mode.

## Issues

* HELP! It won't compile!
  * If you get an error about failing to find `uploadXEX.bat`, right click on the XboxTLS solution, go to Properties > configuration properties > Build Events > Post-Build Events, and remove the command line field.
  * Try to determine whether the error message is an error in the code, or an error in the build system. If you have not edited the code, something is likely incorrectly configured.
* The program crashed when running it on the Xbox
  * Use Xbox Watson to determine which part of the code likely caused the error
