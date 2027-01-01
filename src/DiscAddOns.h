#ifndef DISC_ADD_ONS_H
#define DISC_ADD_ONS_H

// ---------------------------------------------------------------------------
// The add-ons a game's own disc carries
// ---------------------------------------------------------------------------
//
// Some games have a package of their own in the disc's content folder:
// Battlefield 3's and 4's HD textures, Need for Speed Rivals'. The game asks
// to install it as it starts, and from a Games on Demand package it can't: it
// goes looking for the disc, and can freeze. Installing a disc puts them in
// the Content folder as well (InstallPlayDiscPackages in GameInstaller.cpp),
// but a game installed before Omni360 did that (v0.44.0), or made into a
// package by a PC tool, goes without.
//
// They're still in the installed game - a package holds the whole disc - so
// they're found there, and copied out by a job on the Queue (EnqueueDiscAddOn
// in FileJobs.h). The DLC dialog lists the ones that aren't installed.

#define MAX_DISC_ADD_ONS 8 // the most seen on one disc is 2, Battlefield Hardline's

struct DiscAddOn
{
    char packagePath[260];     // the installed game's, which it's in
    char fileName[44];         // its own, kept when it's installed
    char name[160];            // what it's called, from its header
    unsigned long long offset; // in the disc's game partition (GodPackageSource)
    unsigned long long size;
};

// The add-ons for titleId in an installed Games on Demand package. Reads the
// drive: the disc's file table as far as its content folder, and the start of
// each package in it. How many; 0 when there are none or it can't be read.
int ListDiscAddOns(const char *packagePath, unsigned long titleId, DiscAddOn *out, int max);

#endif
