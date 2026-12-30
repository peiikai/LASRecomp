// Contextual forms and visual ordering for the UTF-16 text writer.
#pragma once

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef int s32;

namespace rtl {

struct ShapeRow { u8 join; u16 iso, fin, ini, med; };
// Presentation forms by Unicode character name.
// kShape[cp - 0x0620] = {join, isolated, final, initial, medial}; join: 0 none, 1 right, 2 dual
static constexpr ShapeRow kShape[0xE0] = {
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0620
    {0, 0xFE80, 0x0000, 0x0000, 0x0000}, // U+0621
    {1, 0xFE81, 0xFE82, 0x0000, 0x0000}, // U+0622
    {1, 0xFE83, 0xFE84, 0x0000, 0x0000}, // U+0623
    {1, 0xFE85, 0xFE86, 0x0000, 0x0000}, // U+0624
    {1, 0xFE87, 0xFE88, 0x0000, 0x0000}, // U+0625
    {2, 0xFE89, 0xFE8A, 0xFE8B, 0xFE8C}, // U+0626
    {1, 0xFE8D, 0xFE8E, 0x0000, 0x0000}, // U+0627
    {2, 0xFE8F, 0xFE90, 0xFE91, 0xFE92}, // U+0628
    {1, 0xFE93, 0xFE94, 0x0000, 0x0000}, // U+0629
    {2, 0xFE95, 0xFE96, 0xFE97, 0xFE98}, // U+062A
    {2, 0xFE99, 0xFE9A, 0xFE9B, 0xFE9C}, // U+062B
    {2, 0xFE9D, 0xFE9E, 0xFE9F, 0xFEA0}, // U+062C
    {2, 0xFEA1, 0xFEA2, 0xFEA3, 0xFEA4}, // U+062D
    {2, 0xFEA5, 0xFEA6, 0xFEA7, 0xFEA8}, // U+062E
    {1, 0xFEA9, 0xFEAA, 0x0000, 0x0000}, // U+062F
    {1, 0xFEAB, 0xFEAC, 0x0000, 0x0000}, // U+0630
    {1, 0xFEAD, 0xFEAE, 0x0000, 0x0000}, // U+0631
    {1, 0xFEAF, 0xFEB0, 0x0000, 0x0000}, // U+0632
    {2, 0xFEB1, 0xFEB2, 0xFEB3, 0xFEB4}, // U+0633
    {2, 0xFEB5, 0xFEB6, 0xFEB7, 0xFEB8}, // U+0634
    {2, 0xFEB9, 0xFEBA, 0xFEBB, 0xFEBC}, // U+0635
    {2, 0xFEBD, 0xFEBE, 0xFEBF, 0xFEC0}, // U+0636
    {2, 0xFEC1, 0xFEC2, 0xFEC3, 0xFEC4}, // U+0637
    {2, 0xFEC5, 0xFEC6, 0xFEC7, 0xFEC8}, // U+0638
    {2, 0xFEC9, 0xFECA, 0xFECB, 0xFECC}, // U+0639
    {2, 0xFECD, 0xFECE, 0xFECF, 0xFED0}, // U+063A
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+063B
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+063C
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+063D
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+063E
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+063F
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0640
    {2, 0xFED1, 0xFED2, 0xFED3, 0xFED4}, // U+0641
    {2, 0xFED5, 0xFED6, 0xFED7, 0xFED8}, // U+0642
    {2, 0xFED9, 0xFEDA, 0xFEDB, 0xFEDC}, // U+0643
    {2, 0xFEDD, 0xFEDE, 0xFEDF, 0xFEE0}, // U+0644
    {2, 0xFEE1, 0xFEE2, 0xFEE3, 0xFEE4}, // U+0645
    {2, 0xFEE5, 0xFEE6, 0xFEE7, 0xFEE8}, // U+0646
    {2, 0xFEE9, 0xFEEA, 0xFEEB, 0xFEEC}, // U+0647
    {1, 0xFEED, 0xFEEE, 0x0000, 0x0000}, // U+0648
    {2, 0xFEEF, 0xFEF0, 0xFBE8, 0xFBE9}, // U+0649
    {2, 0xFEF1, 0xFEF2, 0xFEF3, 0xFEF4}, // U+064A
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+064B
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+064C
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+064D
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+064E
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+064F
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0650
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0651
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0652
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0653
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0654
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0655
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0656
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0657
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0658
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0659
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+065A
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+065B
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+065C
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+065D
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+065E
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+065F
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0660
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0661
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0662
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0663
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0664
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0665
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0666
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0667
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0668
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0669
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+066A
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+066B
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+066C
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+066D
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+066E
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+066F
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0670
    {1, 0xFB50, 0xFB51, 0x0000, 0x0000}, // U+0671
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0672
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0673
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0674
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0675
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0676
    {0, 0xFBDD, 0x0000, 0x0000, 0x0000}, // U+0677
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0678
    {2, 0xFB66, 0xFB67, 0xFB68, 0xFB69}, // U+0679
    {2, 0xFB5E, 0xFB5F, 0xFB60, 0xFB61}, // U+067A
    {2, 0xFB52, 0xFB53, 0xFB54, 0xFB55}, // U+067B
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+067C
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+067D
    {2, 0xFB56, 0xFB57, 0xFB58, 0xFB59}, // U+067E
    {2, 0xFB62, 0xFB63, 0xFB64, 0xFB65}, // U+067F
    {2, 0xFB5A, 0xFB5B, 0xFB5C, 0xFB5D}, // U+0680
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0681
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0682
    {2, 0xFB76, 0xFB77, 0xFB78, 0xFB79}, // U+0683
    {2, 0xFB72, 0xFB73, 0xFB74, 0xFB75}, // U+0684
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0685
    {2, 0xFB7A, 0xFB7B, 0xFB7C, 0xFB7D}, // U+0686
    {2, 0xFB7E, 0xFB7F, 0xFB80, 0xFB81}, // U+0687
    {1, 0xFB88, 0xFB89, 0x0000, 0x0000}, // U+0688
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0689
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+068A
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+068B
    {1, 0xFB84, 0xFB85, 0x0000, 0x0000}, // U+068C
    {1, 0xFB82, 0xFB83, 0x0000, 0x0000}, // U+068D
    {1, 0xFB86, 0xFB87, 0x0000, 0x0000}, // U+068E
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+068F
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0690
    {1, 0xFB8C, 0xFB8D, 0x0000, 0x0000}, // U+0691
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0692
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0693
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0694
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0695
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0696
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0697
    {1, 0xFB8A, 0xFB8B, 0x0000, 0x0000}, // U+0698
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+0699
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+069A
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+069B
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+069C
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+069D
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+069E
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+069F
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A0
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A1
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A2
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A3
    {2, 0xFB6A, 0xFB6B, 0xFB6C, 0xFB6D}, // U+06A4
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A5
    {2, 0xFB6E, 0xFB6F, 0xFB70, 0xFB71}, // U+06A6
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A7
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06A8
    {2, 0xFB8E, 0xFB8F, 0xFB90, 0xFB91}, // U+06A9
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06AA
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06AB
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06AC
    {2, 0xFBD3, 0xFBD4, 0xFBD5, 0xFBD6}, // U+06AD
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06AE
    {2, 0xFB92, 0xFB93, 0xFB94, 0xFB95}, // U+06AF
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B0
    {2, 0xFB9A, 0xFB9B, 0xFB9C, 0xFB9D}, // U+06B1
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B2
    {2, 0xFB96, 0xFB97, 0xFB98, 0xFB99}, // U+06B3
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B4
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B5
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B6
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B7
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B8
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06B9
    {1, 0xFB9E, 0xFB9F, 0x0000, 0x0000}, // U+06BA
    {2, 0xFBA0, 0xFBA1, 0xFBA2, 0xFBA3}, // U+06BB
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06BC
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06BD
    {2, 0xFBAA, 0xFBAB, 0xFBAC, 0xFBAD}, // U+06BE
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06BF
    {1, 0xFBA4, 0xFBA5, 0x0000, 0x0000}, // U+06C0
    {2, 0xFBA6, 0xFBA7, 0xFBA8, 0xFBA9}, // U+06C1
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06C2
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06C3
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06C4
    {1, 0xFBE0, 0xFBE1, 0x0000, 0x0000}, // U+06C5
    {1, 0xFBD9, 0xFBDA, 0x0000, 0x0000}, // U+06C6
    {1, 0xFBD7, 0xFBD8, 0x0000, 0x0000}, // U+06C7
    {1, 0xFBDB, 0xFBDC, 0x0000, 0x0000}, // U+06C8
    {1, 0xFBE2, 0xFBE3, 0x0000, 0x0000}, // U+06C9
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06CA
    {1, 0xFBDE, 0xFBDF, 0x0000, 0x0000}, // U+06CB
    {2, 0xFBFC, 0xFBFD, 0xFBFE, 0xFBFF}, // U+06CC
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06CD
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06CE
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06CF
    {2, 0xFBE4, 0xFBE5, 0xFBE6, 0xFBE7}, // U+06D0
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D1
    {1, 0xFBAE, 0xFBAF, 0x0000, 0x0000}, // U+06D2
    {1, 0xFBB0, 0xFBB1, 0x0000, 0x0000}, // U+06D3
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D4
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D5
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D6
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D7
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D8
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06D9
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06DA
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06DB
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06DC
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06DD
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06DE
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06DF
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E0
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E1
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E2
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E3
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E4
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E5
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E6
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E7
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E8
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06E9
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06EA
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06EB
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06EC
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06ED
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06EE
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06EF
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F0
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F1
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F2
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F3
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F4
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F5
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F6
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F7
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F8
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06F9
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06FA
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06FB
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06FC
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06FD
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06FE
    {0, 0x0000, 0x0000, 0x0000, 0x0000}, // U+06FF
};
enum { kZwsp = 0x200B, kTatweel = 0x0640, kLam = 0x0644 };

// ---------------------------------------------------------------- joining

inline bool is_mark(u32 c) {
    return (c >= 0x064B && c <= 0x065F) || c == 0x0670 || (c >= 0x06D6 && c <= 0x06ED && c != 0x06DD && c != 0x06DE && c != 0x06E5 && c != 0x06E6 && c != 0x06E9);
}

inline const ShapeRow* row(u32 c) {
    if (c < 0x0620 || c >= 0x0700) return 0;
    const ShapeRow* r = &kShape[c - 0x0620];
    return r->iso ? r : 0;
}

// Joining type: 0 none, 1 right-joining, 2 dual-joining, 3 join-causing (tatweel).
inline int join_type(u32 c) {
    if (c == kTatweel) return 3;
    const ShapeRow* r = row(c);
    return r ? r->join : 0;
}

inline bool joins_to_prev(u32 c) { int j = join_type(c); return j != 0; }

// Lam-alef ligature forms for an alef variant; returns false for other letters.
inline bool lam_alef(u32 alef, u16* iso = 0, u16* fin = 0) {
    u16 a, b;
    switch (alef) {
    case 0x0622: a = 0xFEF5; b = 0xFEF6; break;
    case 0x0623: a = 0xFEF7; b = 0xFEF8; break;
    case 0x0625: a = 0xFEF9; b = 0xFEFA; break;
    case 0x0627: a = 0xFEFB; b = 0xFEFC; break;
    default: return false;
    }
    if (iso) *iso = a;
    if (fin) *fin = b;
    return true;
}

// Base letter for an already shaped presentation form (0 if none).
inline u32 unshape(u32 c) {
    if (c < 0xFB50 || c > 0xFEFC) return 0;
    struct Reverse {
        u16 base[0xFEFD - 0xFB50] = {};
        constexpr Reverse() {
            for (u16 i = 0; i < 0xE0; ++i) {
                const ShapeRow& r = kShape[i];
                if (r.iso) base[r.iso - 0xFB50] = i + 0x0620;
                if (r.fin) base[r.fin - 0xFB50] = i + 0x0620;
                if (r.ini) base[r.ini - 0xFB50] = i + 0x0620;
                if (r.med) base[r.med - 0xFB50] = i + 0x0620;
            }
        }
    };
    static constexpr Reverse map;
    return map.base[c - 0xFB50];
}

// Which neighbours a presentation form is drawn joined to; false for one the shaping never makes.
inline bool form_joins(u32 c, bool* to_prev, bool* to_next) {
    if (u32 base = unshape(c)) {
        const ShapeRow* r = row(base);
        *to_prev = c == r->fin || c == r->med;
        *to_next = c == r->ini || c == r->med;
        return true;
    }
    for (u32 alef = 0x0622; alef <= 0x0627; ++alef) {
        u16 iso, fin;
        if (!lam_alef(alef, &iso, &fin)) continue;
        *to_prev = c == fin;
        *to_next = false;
        if (c == iso || c == fin) return true;
    }
    return false;
}

// What follows the MSBT tag at p: 0x0E, group, type, payload size in bytes, payload; or 0x0F, group, type. A tag that
// doesn't fit before end ends the text.
inline const u16* after_tag(const u16* p, const u16* end) {
    long long left = end - p, n = 3;
    if (*p == 0x0E) {
        if (left < 4) return end;
        n = 4 + (p[3] >> 1);
    }
    return n < left ? p + n : end;
}

// Next visible character from p on, skipping MSBT tags and transparent marks. Stops at control characters; 0 at end.
inline u32 peek_next(const u16* p, const u16* end) {
    for (int guard = 0; guard < 64 && p < end; ++guard) {
        u32 c = *p;
        if (c == 0x0E || c == 0x0F) { p = after_tag(p, end); continue; }
        if (is_mark(c)) { ++p; continue; }
        return c;
    }
    return 0;
}

// Shaping state of one reader object (one pass over one string).
struct ReaderState {
    const void* key;      // reader object address
    const u16* next;      // pointer the reader will read next if the pass continues
    u8 prev_joins;        // previous visible letter joins towards this one
    u8 skip_alef;         // the previous lam became a lam-alef ligature
    u8 pad[6];
};

struct ShapeOptions { u8 strip_marks; };

// Contextual form for c at p (p points at c itself, end past the last character of the text).
inline u32 shape_at(ReaderState& st, const u16* p, const u16* end, u32 c, const ShapeOptions& opt) {
    if (u32 base = unshape(c)) c = base;  // tolerate pre-shaped input

    if (is_mark(c)) return opt.strip_marks ? kZwsp : c;  // transparent: state unchanged

    if (st.skip_alef && lam_alef(c)) {
        st.skip_alef = 0;
        st.prev_joins = 0;  // the ligature ends the joining run
        return kZwsp;       // PrintImpl and CalcRect skip it before the glyph lookup: no glyph needed, no advance
    }
    st.skip_alef = 0;

    int jt = join_type(c);
    if (jt == 0) {                      // hamza: isolated form (the deco fonts only map PF-B)
        st.prev_joins = 0;
        const ShapeRow* r = row(c);
        return r ? r->iso : c;
    }
    if (jt == 3) { st.prev_joins = 1; return c; }  // tatweel keeps joining

    bool prev = st.prev_joins;
    u32 n = peek_next(p + 1, end);
    if (u32 b = unshape(n)) n = b;

    if (c == kLam) {
        u16 iso, fin;
        if (lam_alef(n, &iso, &fin)) {
            st.skip_alef = 1;
            st.prev_joins = 0;
            return prev ? fin : iso;
        }
    }

    const ShapeRow* r = row(c);
    bool next = (jt == 2) && joins_to_prev(n);
    st.prev_joins = (jt == 2);
    if (prev && next) return r->med ? r->med : r->fin;
    if (prev) return r->fin ? r->fin : r->iso;
    if (next) return r->ini ? r->ini : r->iso;
    return r->iso;
}

// What the game's reader gets for the character at p: letters in their contextual form, anything else unchanged.
// The game also reads the character at end, which it then drops.
inline u32 read_shaped(ReaderState& st, const u16* p, const u16* end, u32 c) {
    if (p < end && (c == 0x0E || c == 0x0F)) {
        // The tag processor consumes the payload without calling the reader again.
        st.next = after_tag(p, end);
        return c;
    }
    st.next = p + 1;
    if (c < 0x0600 || (c > 0x06FF && c < 0xFB50) || c > 0xFEFC) {
        st.prev_joins = st.skip_alef = 0;
        return c;
    }
    return shape_at(st, p, end, c, {1});
}

// ---------------------------------------------------------------- bidi

enum Bidi : u8 { L, R, AL, EN, ES, ET, AN, CS, NSM, BN, B, S, WS, ON };

inline Bidi bidi_class(u32 c) {
    if (c >= 'A' && c <= 'Z') return L;
    if (c >= 'a' && c <= 'z') return L;
    if (c >= '0' && c <= '9') return EN;
    if (c < 0x80) {
        switch (c) {
        case ' ': return WS;
        case '\t': case 0x0B: case 0x1F: return S;
        case '\n': case '\r': case 0x1C: case 0x1D: case 0x1E: return B;
        case '+': case '-': return ES;
        case '#': case '$': case '%': return ET;
        case ',': case '.': case '/': case ':': return CS;
        default: return c < 0x20 || c == 0x7F ? BN : ON;
        }
    }
    if (c == 0x00A0) return CS;
    if ((c >= 0x00A2 && c <= 0x00A5) || c == 0x00B0 || c == 0x00B1) return ET;
    if (c == 0x00AA || c == 0x00B5 || c == 0x00BA) return L;
    if (c >= 0x00C0 && c <= 0x024F && c != 0x00D7 && c != 0x00F7) return L;
    if (c >= 0x0370 && c <= 0x058F) return L;  // Greek, Cyrillic, Armenian
    if (c >= 0x0590 && c <= 0x05FF) return R;
    if (c >= 0x0600 && c <= 0x06FF) {
        if (c >= 0x0660 && c <= 0x0669) return AN;
        if (c == 0x066B || c == 0x066C) return AN;
        if (c >= 0x06F0 && c <= 0x06F9) return EN;
        if (c == 0x060C) return CS;
        if (c == 0x0609 || c == 0x060A || c == 0x066A) return ET;
        if (is_mark(c)) return NSM;
        return AL;
    }
    if (c >= 0x0750 && c <= 0x077F) return AL;
    if (c >= 0x08A0 && c <= 0x08FF) return AL;
    if (c >= 0x2000 && c <= 0x200A) return WS;
    if (c == 0x200B || c == 0x200C || c == 0x200D || (c >= 0x2060 && c <= 0x2064) || c == 0xFEFF) return BN;
    if (c == 0x200E) return L;
    if (c == 0x200F) return R;
    if (c == 0x2028 || c == 0x205F || c == 0x3000) return WS;
    if (c == 0x2029) return B;
    if (c >= 0x2030 && c <= 0x2034) return ET;
    if (c >= 0x20A0 && c <= 0x20CF) return ET;
    if (c == 0x2212) return ES;
    if (c >= 0x3040 && c <= 0x9FFF) return L;   // kana, CJK
    if (c >= 0xAC00 && c <= 0xD7A3) return L;   // Hangul
    if (c >= 0xE000 && c <= 0xF8FF) return L;   // game icons: adjacent icons keep their order
    if (c >= 0xFB1D && c <= 0xFB4F) return R;
    if (c >= 0xFB50 && c <= 0xFDFF) return AL;
    if (c >= 0xFE70 && c <= 0xFEFE) return AL;
    if (c >= 0xFF21 && c <= 0xFF3A) return L;
    if (c >= 0xFF41 && c <= 0xFF5A) return L;
    if (c >= 0xFF10 && c <= 0xFF19) return EN;
    return ON;
}

inline bool is_rtl_char(u32 c) { Bidi b = bidi_class(c); return b == R || b == AL; }

inline bool is_mirrored(u32 c) {
    switch (c) {
    case '(': case ')': case '[': case ']': case '{': case '}': case '<': case '>':
    case 0x00AB: case 0x00BB: case 0x2039: case 0x203A:
    case 0xFF08: case 0xFF09: case 0xFF3B: case 0xFF3D:
        return true;
    }
    return false;
}

// First strong direction in the codes, -1 if none: 0 LTR, 1 RTL.
inline int first_strong(const u16* codes, int n) {
    for (int i = 0; i < n; ++i) {
        Bidi b = bidi_class(codes[i]);
        if (b == L) return 0;
        if (b == R || b == AL) return 1;
    }
    return -1;
}

// Resolve embedding levels for one line of characters (UAX #9 W1-W7, N1-N2,
// I1-I2, L1; no explicit embeddings, no bracket pairs). levels[i] receives
// the level of codes[i]; returns the highest level.
inline int resolve_levels(const u16* codes, int n, int para, u8* types, u8* levels) {
    for (int i = 0; i < n; ++i) types[i] = bidi_class(codes[i]);
    Bidi sos = para ? R : L;
    // W1
    for (int i = 0; i < n; ++i)
        if (types[i] == NSM) types[i] = i ? (types[i - 1] == BN ? (u8)ON : types[i - 1]) : sos;
    // W2, W3
    Bidi last = sos;
    for (int i = 0; i < n; ++i) {
        Bidi t = (Bidi)types[i];
        if (t == L || t == R || t == AL) last = t;
        else if (t == EN && last == AL) types[i] = AN;
    }
    for (int i = 0; i < n; ++i) if (types[i] == AL) types[i] = R;
    // W4
    for (int i = 1; i + 1 < n; ++i) {
        if (types[i] == ES && types[i - 1] == EN && types[i + 1] == EN) types[i] = EN;
        else if (types[i] == CS && types[i - 1] == EN && types[i + 1] == EN) types[i] = EN;
        else if (types[i] == CS && types[i - 1] == AN && types[i + 1] == AN) types[i] = AN;
    }
    // W5
    for (int i = 0; i < n; ++i) {
        if (types[i] != ET) continue;
        int j = i;
        while (j < n && types[j] == ET) ++j;
        bool en = (i > 0 && types[i - 1] == EN) || (j < n && types[j] == EN);
        for (int k = i; k < j; ++k) if (en) types[k] = EN;
        i = j - 1;
    }
    // W6
    for (int i = 0; i < n; ++i)
        if (types[i] == ES || types[i] == ET || types[i] == CS) types[i] = ON;
    // W7
    last = sos;
    for (int i = 0; i < n; ++i) {
        if (types[i] == L || types[i] == R) last = (Bidi)types[i];
        else if (types[i] == EN && last == L) types[i] = L;
    }
    // N1, N2
    for (int i = 0; i < n; ++i) {
        Bidi t = (Bidi)types[i];
        if (!(t == ON || t == WS || t == S || t == B || t == BN)) continue;
        int j = i;
        while (j < n && (types[j] == ON || types[j] == WS || types[j] == S || types[j] == B || types[j] == BN)) ++j;
        Bidi before = i ? (Bidi)types[i - 1] : sos;
        Bidi after = j < n ? (Bidi)types[j] : sos;
        if (before == EN || before == AN) before = R;
        if (after == EN || after == AN) after = R;
        Bidi set = (before == after) ? before : (para ? R : L);
        for (int k = i; k < j; ++k) types[k] = set;
        i = j - 1;
    }
    // I1, I2
    int maxl = para;
    for (int i = 0; i < n; ++i) {
        int lv = para;
        Bidi t = (Bidi)types[i];
        if (!para) { if (t == R) lv = 1; else if (t == AN || t == EN) lv = 2; }
        else { if (t == L || t == EN || t == AN) lv = 2; }
        levels[i] = (u8)lv;
        if (lv > maxl) maxl = lv;
    }
    // L1: trailing whitespace and separators take the paragraph level.
    for (int i = n - 1; i >= 0; --i) {
        Bidi o = bidi_class(codes[i]);
        if (o == WS || o == S || o == BN) levels[i] = (u8)para; else break;
    }
    for (int i = 0; i < n; ++i) {
        Bidi o = bidi_class(codes[i]);
        if (o == S || o == B) {
            levels[i] = (u8)para;
            for (int k = i - 1; k >= 0; --k) {
                Bidi p = bidi_class(codes[k]);
                if (p == WS || p == BN) levels[k] = (u8)para; else break;
            }
        }
    }
    return maxl;
}

// L2: visual order (order[v] = logical index shown at visual position v).
inline void visual_order(const u8* levels, int n, int maxl, u16* order) {
    for (int i = 0; i < n; ++i) order[i] = (u16)i;
    int lowest_odd = maxl + 1;   // no odd level on the line: nothing is reversed (a pure LTR run keeps its order)
    for (int i = 0; i < n; ++i) if ((levels[i] & 1) && levels[i] < lowest_odd) lowest_odd = levels[i];
    for (int lv = maxl; lv >= lowest_odd && lv >= 1; --lv) {
        for (int i = 0; i < n; ++i) {
            if (levels[order[i]] < lv) continue;
            int j = i;
            while (j < n && levels[order[j]] >= lv) ++j;
            for (int a = i, b = j - 1; a < b; ++a, --b) { u16 t = order[a]; order[a] = order[b]; order[b] = t; }
            i = j - 1;
        }
    }
}

// ---------------------------------------------------------------- line layout

struct LineScratch { u8* types; u8* levels; u16* order; float* width; float* gap; };

// Reorders one laid-out line. x0/x1 are the pen spans of each glyph in logical
// order (as nn::font advanced them, left to right). Writes the new pen start
// for every glyph into nx0 and sets flip[i] for mirrored glyphs drawn RTL.
// lead: how far the first glyph starts behind the start of the line. The line keeps
// its extent [x0[0] - lead, x1[n-1]]. Returns false when nothing moves.
inline bool reorder_line(const u16* codes, const float* x0, const float* x1, int n, int para,
                         LineScratch& s, float* nx0, u8* flip, float lead = 0.0f) {
    if (n <= 0) return false;
    int maxl = resolve_levels(codes, n, para, s.types, s.levels);
    if (maxl == 0) return false;
    visual_order(s.levels, n, maxl, s.order);
    for (int k = 0; k < n; ++k) {
        s.width[k] = x1[k] - x0[k];
        s.gap[k] = k ? x0[k] - x1[k - 1] : lead;  // char spacing + kerning before glyph k
    }
    float pos = x0[0] - lead;
    for (int v = 0; v < n; ++v) {
        int k = s.order[v];
        if (s.levels[k] & 1) { nx0[k] = pos; pos += s.width[k] + s.gap[k]; }  // RTL: gap on its right
        else { nx0[k] = pos + s.gap[k]; pos += s.gap[k] + s.width[k]; }
        flip[k] = (s.levels[k] & 1) && is_mirrored(codes[k]);
    }
    return true;
}

}  // namespace rtl
