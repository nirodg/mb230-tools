/* vestel_keys.h — native IR key table for the Vestel 17MB230 (MEDION-RC43XX remote).
 *
 * Reverse-engineered from aurora.elf (Ghidra 12.1.4) + a live memory dump of the
 * runtime-populated mapVestelKey table, cross-referenced with ice_keymapping_db.xml.
 *
 * Decode chain (see .session-guardian/CURRENT_STATE.md):
 *   open("/dev/ttyS2")  c_cflag=0x18b2 (115200 8N1 CLOCAL CREAD)
 *   frame:  FF FF <cmd> <v0 v1 v2 v3>      cmd='P'(0x50)=press  '^'(0x5e)=release
 *   command byte = v3  (= frame[6])        (raw&0xff; raw = v0<<24|v1<<16|v2<<8|v3)
 *   mapVestelKey(command) -> key id (512..653), or 753 (unknown)
 *   key id -> name via the ice key table below
 *
 * The table at 0x18768ec is uint16_t[654] populated at runtime by
 * _profileloadkeydefinitions(): table[key_id] = reverse_byte(Profile_GetRemoteControllerCode(name)).
 * The entries below are the live values (command byte for each key id). Entries
 * absent from the remote are 0xff (empty).
 */

#ifndef VESTEL_KEYS_H
#define VESTEL_KEYS_H

/* key_id (512..653) -> command byte. 0xff = not present on this remote. */
static const unsigned short VESTEL_KEY_TABLE[142] = {
    /* 512 KeyZero       */ 0x0000,
    /* 513 KeyOne        */ 0x0001,
    /* 514 KeyTwo        */ 0x0002,
    /* 515 KeyThree      */ 0x0003,
    /* 516 KeyFour       */ 0x0004,
    /* 517 KeyFive       */ 0x0005,
    /* 518 KeySix        */ 0x0006,
    /* 519 KeySeven      */ 0x0007,
    /* 520 KeyEight      */ 0x0008,
    /* 521 KeyNine       */ 0x0009,
    /* 522 KeyUp         */ 0x0014,
    /* 523 KeyDown       */ 0x0013,
    /* 524 KeyLeft       */ 0x0015,
    /* 525 KeyRight      */ 0x0016,
    /* 526 KeySelect     */ 0x0035,
    /* 527 KeyText       */ 0x00ff,
    /* 528 KeyExit       */ 0x000a,
    /* 529 KeyRed        */ 0x0037,
    /* 530 KeyGreen      */ 0x0036,
    /* 531 KeyYellow     */ 0x0032,
    /* 532 KeyBlue       */ 0x0034,
    /* 533 KeyStop       */ 0x0018,
    /* 534 KeyPlay       */ 0x0019,
    /* 535 KeyPause      */ 0x0031,
    /* 536 KeySkipBack   */ 0x00ff,
    /* 537 KeySkipFwd    */ 0x00ff,
    /* 538 KeyRewind     */ 0x001b,
    /* 539 KeyFforward   */ 0x001c,
    /* 540 KeyPlayPause  */ 0x00ff,
    /* 541 KeyTextPatMix */ 0x003c,
    /* 542 KeyMix        */ 0x00ff,
    /* 543 KeyPower      */ 0x000c,
    /* 544 KeyVolumeUp   */ 0x0010,
    /* 545 KeyVolumeDown */ 0x0011,
    /* 546 KeyMute       */ 0x000d,
    /* 547 KeyProgramUp  */ 0x0020,
    /* 548 KeyProgramDown*/ 0x0021,
    /* 549 KeyTv         */ 0x00ff,
    /* 550 KeyVideo      */ 0x00ff,
    /* 551 KeyAudio      */ 0x00ff,
    /* 552 KeyAux        */ 0x0038,
    /* 553 KeyRadio      */ 0x00ff,
    /* 554 KeyServices   */ 0x00ff,
    /* 555 KeyFavourites */ 0x00ff,
    /* 556 KeyInfo       */ 0x0012,
    /* 557 KeyMenu       */ 0x0030,
    /* 558 KeySubtitle   */ 0x00ff,
    /* 559 KeyWide       */ 0x00ff,
    /* 560 KeyEpg        */ 0x002f,
    /* 561 KeyPrevious   */ 0x00ff,
    /* 562 KeyPageUp     */ 0x00ff,
    /* 563 KeyPageDown   */ 0x00ff,
    /* 564 KeyPreset     */ 0x00ff,
    /* 565 KeyPip        */ 0x00ff,
    /* 566 KeyPipPgUp    */ 0x00ff,
    /* 567 KeyPipPgDown  */ 0x00ff,
    /* 568 KeyPap        */ 0x00ff,
    /* 569 KeyPipPap     */ 0x00ff,
    /* 570 KeyPipSwap    */ 0x00ff,
    /* 571 KeyPapSwap    */ 0x00ff,
    /* 572 KeySwap       */ 0x00ff,
    /* 573 KeyToggleWin  */ 0x00ff,
    /* 574 KeySleep      */ 0x00ff,
    /* 575 KeyLang       */ 0x000f,
    /* 576 KeyMhpApp     */ 0x00ff,
    /* 577 KeyMhpTv      */ 0x00ff,
    /* 578 KeyMhpBack    */ 0x00ff,
    /* 579 KeyRecord     */ 0x0033,
    /* 580 KeyTimers     */ 0x00ff,
    /* 581 KeyPlaylist   */ 0x00ff,
    /* 582 KeyTextMix    */ 0x00ff,
    /* 583 KeyTextHold   */ 0x00ff,
    /* 584 KeyTextReveal */ 0x00ff,
    /* 585 KeyTextIndex  */ 0x00ff,
    /* 586 KeyTextSubp   */ 0x00ff,
    /* 587 KeyTextUpdate */ 0x00ff,
    /* 588 KeyMhpEpg     */ 0x00ff,
    /* 589 KeyPc         */ 0x00ff,
    /* 590 KeyDual       */ 0x00ff,
    /* 591 KeyMediaBrowser*/ 0x00ff,
    /* 592 KeyInternet   */ 0x00ff,
    /* 593 KeyQuick      */ 0x00ff,
    /* 594 KeyMultimedia */ 0x00ff,
    /* 595 KeyOptions    */ 0x00ff,
    /* 596 KeyDevices    */ 0x00ff,
    /* 597 KeyChannels   */ 0x00ff,
    /* 598 KeyPrev       */ 0x00ff,
    /* 599 KeyNext       */ 0x00ff,
    /* 600 KeyHelp       */ 0x00ff,
    /* 601 KeyEffects    */ 0x00ff,
    /* 602 KeyYahoo      */ 0x00ff,
    /* 603 KeyFullExit   */ 0x0025,
    /* 604 KeyTVDVD      */ 0x00ff,
    /* 605 KeyMyButton   */ 0x003b,
    /* 606 KeyLongMyBtn  */ 0x003b,
    /* 607 KeyMyButton2  */ 0x001a,
    /* 608 KeyLongMyBtn2 */ 0x001a,
    /* 609 KeyPrevTrack  */ 0x00ff,
    /* 610 KeyNextTrack  */ 0x00ff,
    /* 611 KeyCatchup    */ 0x00ff,
    /* 612 KeyInteractive*/ 0x00ff,
    /* 613 KeySocial     */ 0x00ff,
    /* 614 KeyVod        */ 0x00ff,
    /* 615 KeyMedia      */ 0x00ff,
    /* 616 KeyFreeze     */ 0x00ff,
    /* 617 KeyAV         */ 0x00ff,
    /* 618 KeyFormat     */ 0x00ff,
    /* 619 KeyMode       */ 0x00ff,
    /* 620 KeyCancel     */ 0x00ff,
    /* 621 KeyTVRadio    */ 0x00ff,
    /* 622 KeyPortal     */ 0x00ff,
    /* 623 KeySignal     */ 0x00ff,
    /* 624 KeyCurvedR    */ 0x00ff,
    /* 625 KeyCurvedL    */ 0x00ff,
    /* 626 KeyEquMode    */ 0x00ff,
    /* 627 KeyMore       */ 0x00ff,
    /* 628 KeyYoutube    */ 0x00ff,
    /* 629 KeyRecordings */ 0x00ff,
    /* 630 KeySearch     */ 0x00ff,
    /* 631 KeyHome       */ 0x00ff,
    /* 632 KeyShowcase   */ 0x00ff,
    /* 633 KeyAudioDesc  */ 0x00ff,
    /* 634 KeyList       */ 0x00ff,
    /* 635 KeyNetflix    */ 0x0027,
    /* 636 KeySearchCloud*/ 0x00ff,
    /* 637 Key3D         */ 0x00ff,
    /* 638 KeyMediaGuide */ 0x00ff,
    /* 639 KeySettings   */ 0x00ff,
    /* 640 KeyAmbilight  */ 0x00ff,
    /* 641 KeyMultiview  */ 0x00ff,
    /* 642 KeySports     */ 0x00ff,
    /* 643 KeyDigitsShort*/ 0x003a,
    /* 644 KeyColorsShort*/ 0x002d,
    /* 645 KeyTricksShort*/ 0x0023,
    /* 646 KeyRakuten    */ 0x00ff,
    /* 647 KeyAmazon     */ 0x003e,
    /* 648 KeyLowBattery */ 0x003f,
    /* 649 KeyMedion     */ 0x003d,
    /* 650 KeyLongPower  */ 0x00ff,
    /* 651 KeyAvsAction  */ 0x00ff,
    /* 652 KeyAvsMute    */ 0x00ff,
    /* 653 KeyEndOfKeys  */ 0x00ff,
};

static const char *const VESTEL_KEY_NAMES[142] = {
    "KeyZero","KeyOne","KeyTwo","KeyThree","KeyFour","KeyFive","KeySix","KeySeven",
    "KeyEight","KeyNine","KeyUp","KeyDown","KeyLeft","KeyRight","KeySelect","KeyText",
    "KeyExit","KeyRed","KeyGreen","KeyYellow","KeyBlue","KeyStop","KeyPlay","KeyPause",
    "KeySkipBackward","KeySkipForward","KeyRewind","KeyFforward","KeyPlayPause",
    "KeyTextPatMix","KeyMix","KeyPower","KeyVolumeUp","KeyVolumeDown","KeyMute",
    "KeyProgramUp","KeyProgramDown","KeyTv","KeyVideo","KeyAudio","KeyAux","KeyRadio",
    "KeyServices","KeyFavourites","KeyInfo","KeyMenu","KeySubtitle","KeyWide","KeyEpg",
    "KeyPrevious","KeyPageUp","KeyPageDown","KeyPreset","KeyPip","KeyPipProgramUp",
    "KeyPipProgramDown","KeyPap","KeyPipPap","KeyPipSwap","KeyPapSwap","KeySwap",
    "KeyToggleWindow","KeySleep","KeyLang","KeyMhpApp","KeyMhpTv","KeyMhpBack",
    "KeyRecord","KeyTimers","KeyPlaylist","KeyTextMix","KeyTextHold","KeyTextReveal",
    "KeyTextIndex","KeyTextSubpage","KeyTextUpdate","KeyMhpEpg","KeyPc","KeyDual",
    "KeyMediaBrowser","KeyInternetSettings","KeyQuick","KeyMultimedia","KeyOptions",
    "KeyDevices","KeyChannels","KeyPrev","KeyNext","KeyHelp","KeyEffects","KeyYahoo",
    "KeyFullExit","KeyTVDVD","KeyMyButton","KeyLongMyButton","KeyMyButton2",
    "KeyLongMyButton2","KeyPreviousTrack","KeyNextTrack","KeyCatchup","KeyInteractive",
    "KeySocial","KeyVod","KeyMedia","KeyFreeze","KeyAV","KeyFormat","KeyMode","KeyCancel",
    "KeyTVRadio","KeyPortal","KeySignal","KeyCurvedRight","KeyCurvedLeft","KeyEquMode",
    "KeyMore","KeyYoutube","KeyRecordings","KeySearch","KeyHome","KeyShowcase",
    "KeyAudioDescription","KeyList","KeyNetflix","KeySearchCloud","Key3D","KeyMediaGuide",
    "KeySettings","KeyAmbilight","KeyMultiview","KeySports","KeyDigitsShortcut",
    "KeyColorsShortcut","KeyTricksShortcut","KeyRakuten","KeyAmazon","KeyLowBattery",
    "KeyMedion","KeyLongPower","KeyAvsAction","KeyAvsMute","KeyEndOfRemoteKeys",
};

/* command byte -> key id (512..653), or -1 if not mapped. */
static inline int vestel_cmd_to_keyid(unsigned char cmd) {
    for (int i = 0; i < 142; i++) {
        if ((VESTEL_KEY_TABLE[i] & 0xff) == cmd) return 512 + i;
    }
    return -1;
}

static inline const char *vestel_keyid_to_name(int keyid) {
    if (keyid < 512 || keyid > 653) return "Unknown";
    return VESTEL_KEY_NAMES[keyid - 512];
}

#endif /* VESTEL_KEYS_H */
