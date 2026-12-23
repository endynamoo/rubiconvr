NVIDIA DLSS FOR RUBICON EYES (A TEST)

This is an optional add-on for the VR mod Rubicon Eyes. It lets an NVIDIA RTX card draw the picture for your headset with
NVIDIA DLSS or DLAA. Without it, and on every other card, the mod works as ever.


WHAT IS IN IT

   rubiconvr_dlss.dll                        our part, a thin layer round NVIDIA's NGX library, which is built into it
   nvngx_dlss.dll                            NVIDIA DLSS itself, unchanged, signed by NVIDIA
   licences\NVIDIA-DLSS-SDK.txt              NVIDIA's licence, which holds for you as well
   licences\NVIDIA-DLSS-third-party.txt      the work of others inside NVIDIA's file, and their licences


HOW TO USE IT

The launcher fetches it, puts it in its place and switches it on: Upscaling, DLSS. By hand: unpack it into the folder that
rubiconvr.asi lies in. It must be of the same version as the mod.
To be rid of it, use the launcher, or delete the two DLLs and this file.

In rubiconvr.log, the line that begins with "upscaling:" says whether DLSS draws, and if not, why.


WHOSE IT IS

Rubicon Eyes is free and open source (MIT licence). This add-on is not. NVIDIA's software belongs to NVIDIA Corporation and
is here under the NVIDIA RTX SDKs License. You may use it with Rubicon Eyes on a PC with an NVIDIA graphics card. You may
not pass it on, use it by itself, change it, take it apart, or remove its notices. NVIDIA may update it over the internet.

This software contains source code provided by NVIDIA Corporation.
It uses the NVIDIA DLSS SDK for NVIDIA RTX(TM) graphics cards. NVIDIA and NVIDIA RTX are trademarks of NVIDIA Corporation.
NVIDIA has neither made nor checked this mod, and does not sponsor or endorse it.
