#include "pptbf.h"

#include <bit>
#include <limits>
#include <new>
#include <type_traits>

#ifdef FILTER_SSE2
#include <emmintrin.h>
#endif

//********************************************************************************************************************
// Reference data from Pascal Guehl's semiproctex work (LGPL 2.1)

namespace pptbf::reference {

constexpr int glPermutation[1024] = {
   673, 514, 228, 3, 157, 394, 315, 202, 123, 20, 606, 878, 605, 77, 926, 117, 581, 850, 1019, 282, 665, 939,
   604, 814, 7, 1006, 922, 27, 28, 835, 30, 822, 285, 255, 851, 400, 330, 927, 38, 39, 119, 240, 176, 391, 295,
   142, 191, 67, 379, 49, 50, 93, 398, 873, 286, 127, 693, 669, 793, 1020, 559, 278, 140, 410, 430, 411, 46, 47,
   736, 13, 481, 160, 246, 772, 318, 82, 367, 660, 78, 291, 863, 445, 727, 483, 745, 968, 622, 894, 838, 661,
   90, 91, 335, 700, 94, 994, 549, 97, 945, 161, 486, 340, 8, 418, 104, 303, 344, 232, 588, 45, 503, 615, 284,
   787, 71, 728, 544, 691, 762, 149, 634, 452, 996, 203, 505, 178, 58, 638, 220, 260, 130, 139, 934, 16, 958,
   631, 194, 967, 511, 195, 441, 181, 1015, 970, 999, 907, 911, 458, 815, 252, 808, 151, 53, 672, 671, 929, 658,
   697, 251, 215, 819, 846, 267, 226, 689, 239, 518, 836, 210, 68, 771, 171, 943, 336, 235, 685, 893, 270, 349,
   839, 180, 914, 182, 125, 901, 504, 597, 978, 862, 189, 783, 976, 1009, 844, 66, 859, 806, 109, 530, 871, 896,
   539, 805, 348, 204, 205, 417, 720, 128, 237, 992, 25, 991, 773, 214, 159, 977, 80, 841, 219, 73, 292, 465,
   813, 320, 225, 163, 227, 993, 229, 230, 231, 913, 407, 904, 371, 256, 872, 238, 65, 833, 306, 242, 243, 385,
   831, 995, 148, 341, 22, 713, 334, 192, 253, 965, 100, 201, 257, 294, 321, 809, 590, 343, 959, 188, 853, 902,
   95, 905, 633, 366, 383, 5, 652, 937, 135, 494, 710, 183, 395, 280, 325, 480, 308, 670, 92, 974, 287, 612,
   431, 855, 589, 607, 677, 722, 949, 342, 353, 523, 299, 300, 301, 356, 738, 450, 305, 402, 268, 359, 854, 576,
   196, 116, 313, 908, 548, 316, 538, 377, 168, 572, 690, 459, 307, 887, 85, 326, 533, 856, 51, 798, 437, 746,
   111, 107, 600, 816, 389, 1022, 382, 743, 567, 358, 528, 923, 439, 323, 223, 103, 373, 350, 351, 32, 776, 397,
   29, 245, 715, 216, 442, 766, 361, 521, 19, 912, 224, 427, 752, 368, 234, 254, 174, 546, 478, 363, 208, 34,
   74, 378, 155, 447, 463, 425, 384, 108, 566, 721, 150, 388, 337, 825, 37, 989, 915, 261, 279, 675, 885, 666,
   596, 903, 401, 571, 24, 852, 657, 75, 169, 36, 409, 990, 560, 786, 1018, 324, 415, 502, 346, 63, 707, 900,
   547, 740, 579, 455, 218, 18, 580, 428, 244, 531, 289, 432, 433, 906, 701, 436, 331, 414, 88, 297, 200, 131,
   443, 115, 594, 703, 217, 129, 678, 552, 406, 121, 453, 870, 561, 884, 86, 310, 562, 557, 823, 462, 381, 1,
   986, 102, 467, 920, 969, 477, 298, 52, 626, 474, 355, 471, 770, 587, 42, 281, 118, 479, 613, 592, 83, 784,
   365, 488, 360, 765, 491, 492, 522, 731, 647, 137, 529, 498, 4, 500, 617, 11, 540, 273, 464, 328, 507, 508,
   490, 197, 369, 364, 15, 961, 290, 988, 264, 629, 1007, 987, 495, 81, 272, 524, 824, 166, 527, 193, 653, 1008,
   880, 532, 889, 69, 535, 536, 812, 723, 712, 955, 422, 542, 718, 637, 954, 510, 421, 794, 236, 120, 868, 412,
   608, 277, 79, 556, 555, 309, 403, 213, 434, 212, 898, 973, 493, 732, 35, 170, 569, 570, 725, 57, 709, 769,
   938, 472, 619, 578, 761, 515, 802, 749, 352, 910, 698, 302, 956, 435, 399, 623, 444, 10, 136, 473, 779, 262,
   405, 598, 526, 475, 897, 602, 739, 879, 370, 283, 271, 944, 89, 610, 792, 599, 429, 639, 132, 616, 803, 618,
   936, 59, 259, 33, 925, 696, 250, 734, 627, 724, 826, 630, 628, 152, 985, 877, 635, 222, 101, 892, 960, 591,
   931, 187, 456, 834, 916, 646, 54, 789, 179, 680, 651, 1004, 857, 460, 64, 206, 748, 156, 499, 184, 0, 952,
   778, 664, 869, 269, 759, 979, 843, 112, 23, 941, 942, 496, 258, 624, 714, 656, 611, 338, 962, 1001, 683, 684,
   935, 643, 681, 275, 413, 509, 207, 692, 755, 1011, 860, 818, 122, 70, 828, 662, 21, 84, 470, 963, 705, 550,
   380, 387, 154, 764, 96, 339, 575, 733, 449, 317, 717, 788, 497, 134, 512, 781, 767, 393, 867, 241, 1021, 553,
   519, 797, 593, 642, 757, 729, 735, 534, 737, 583, 791, 72, 668, 742, 14, 1013, 890, 585, 141, 565, 830, 795,
   751, 296, 753, 754, 485, 849, 26, 758, 980, 332, 423, 747, 625, 327, 345, 645, 114, 87, 347, 609, 420, 774,
   319, 322, 655, 162, 777, 883, 595, 780, 957, 782, 304, 31, 785, 173, 167, 649, 760, 153, 1012, 614, 948, 886,
   601, 796, 730, 997, 799, 659, 333, 489, 874, 804, 667, 875, 807, 790, 933, 810, 848, 506, 60, 487, 586, 372,
   817, 636, 221, 98, 821, 554, 708, 876, 964, 124, 165, 469, 829, 704, 248, 641, 741, 543, 288, 858, 953, 147,
   454, 840, 12, 76, 190, 461, 845, 837, 847, 44, 891, 687, 158, 516, 265, 199, 482, 1000, 971, 266, 654, 438,
   861, 177, 525, 864, 865, 468, 702, 551, 56, 568, 408, 390, 811, 476, 679, 881, 558, 632, 249, 314, 41, 882,
   621, 577, 396, 711, 55, 888, 138, 145, 133, 311, 448, 603, 895, 983, 110, 563, 744, 172, 650, 564, 209, 775,
   113, 573, 376, 211, 185, 688, 146, 582, 517, 584, 424, 620, 917, 918, 919, 866, 921, 676, 827, 924, 43, 975,
   966, 928, 466, 930, 233, 932, 644, 446, 99, 106, 501, 768, 440, 998, 198, 820, 175, 541, 695, 946, 329, 186,
   719, 950, 951, 357, 17, 545, 263, 40, 726, 386, 947, 756, 404, 537, 374, 62, 640, 247, 457, 686, 520, 143,
   842, 126, 763, 2, 451, 513, 663, 682, 706, 972, 981, 982, 9, 984, 426, 694, 144, 674, 419, 362, 105, 416,
   832, 48, 909, 274, 1002, 574, 293, 164, 484, 699, 1003, 312, 354, 276, 801, 648, 940, 1010, 800, 1005, 899,
   1014, 61, 1016, 1017, 392, 716, 6, 750, 375, 1023
};

constexpr float glNoise[1024] = {
   -0.20707f, 0.680971f, -0.293328f, -0.106833f, -0.362614f, 0.772857f, -0.968834f, 0.16818f, -0.681263f,
   -0.232568f, 0.382009f, -0.882282f, 0.799709f, -0.672908f, -0.681857f, 0.0661294f, 0.208288f, 0.165398f,
   -0.460058f, -0.219044f, -0.413199f, 0.484755f, -0.402949f, -0.848924f, -0.190035f, 0.714756f, 0.883937f,
   0.325661f, 0.692952f, -0.99449f, -0.0752415f, 0.0651921f, 0.575753f, -0.468776f, 0.965505f, -0.38643f,
   0.20171f, 0.217431f, -0.575122f, 0.77179f, -0.390686f, -0.69628f, -0.324676f, -0.225046f, 0.28722f,
   0.507107f, 0.207232f, 0.0632565f, -0.0812794f, 0.304977f, -0.345638f, 0.892741f, -0.26392f, 0.887781f,
   -0.985143f, 0.0331999f, -0.454458f, -0.951402f, 0.183909f, -0.590073f, 0.755387f, -0.881263f, -0.478315f,
   -0.394342f, 0.78299f, -0.00360388f, 0.420051f, -0.427172f, 0.729847f, 0.351081f, -0.08302f, 0.919271f,
   0.549351f, -0.246897f, -0.542722f, -0.290932f, -0.399364f, 0.339532f, 0.437933f, 0.131909f, 0.648931f,
   -0.218776f, 0.637533f, 0.688017f, -0.639064f, 0.886792f, -0.150226f, 0.0413315f, -0.868712f, 0.827016f,
   0.765169f, 0.522728f, -0.202155f, 0.376514f, 0.523097f, -0.189982f, -0.749498f, -0.0307322f, -0.555075f,
   0.746242f, 0.0576438f, -0.997172f, 0.721028f, -0.962605f, 0.629784f, -0.514232f, -0.370856f, 0.931465f,
   0.87112f, 0.618863f, -0.0157817f, -0.559729f, 0.152707f, -0.421942f, -0.357866f, -0.477353f, -0.652024f,
   -0.996365f, -0.910432f, -0.517651f, -0.169098f, 0.403249f, -0.556309f, 0.00782073f, -0.86594f, -0.213873f,
   -0.0410469f, -0.563716f, -0.560977f, 0.832406f, -0.299556f, -0.614612f, -0.57753f, 0.267363f, -0.892869f,
   0.566823f, -0.938652f, -0.111807f, -0.647174f, 0.86436f, 0.819297f, -0.0543103f, 0.743391f, 0.391135f,
   0.860379f, -0.0898189f, -0.202866f, 0.786608f, 0.387094f, 0.677469f, 0.479398f, 0.302539f, 0.356308f,
   0.154425f, -0.453763f, 0.870776f, 0.323878f, -0.905175f, -0.253923f, 0.23639f, -0.702744f, -0.245389f,
   0.289183f, -0.948624f, 0.682761f, -0.845962f, 0.485268f, -0.488028f, 0.803688f, -0.244705f, -0.36094f,
   -0.57713f, 0.297065f, -0.49737f, -0.542711f, -0.498156f, 0.886442f, -0.72657f, -0.459878f, 0.0974144f,
   -0.351957f, 0.73016f, -0.406593f, 0.360119f, 0.666294f, 0.752615f, 0.299329f, -0.853769f, 0.797094f,
   -0.492837f, 0.222637f, 0.68378f, 0.664039f, -0.254826f, 0.514096f, -0.78157f, 0.701624f, 0.118659f,
   0.715161f, -0.313806f, 0.383539f, -0.309605f, 0.787169f, 0.917416f, -0.75653f, 0.963089f, -0.88995f,
   0.229553f, -0.923747f, -0.247055f, 0.0512097f, -0.436152f, 0.121076f, 0.214486f, 0.632879f, -0.10693f,
   -0.945777f, -0.056292f, -0.430203f, -0.414553f, -0.60864f, -0.964841f, 0.659198f, 0.146331f, -0.790439f,
   0.465953f, -0.761805f, -0.552223f, 0.894506f, 0.478103f, 0.642714f, 0.652263f, -0.49804f, -0.487009f,
   -0.323614f, -0.223557f, 0.054637f, -0.467182f, -0.197559f, 0.741789f, -0.908216f, -0.410852f, -0.211507f,
   0.120005f, -0.378358f, 0.645154f, -0.049037f, -0.817713f, -0.475198f, 0.834088f, 0.956872f, -0.335813f,
   0.804148f, -0.51873f, -0.253671f, 0.504572f, -0.0843452f, 0.801256f, -0.154211f, 0.131847f, 0.940924f,
   -0.292258f, -0.136987f, -0.641817f, -0.569362f, -0.325646f, -0.0912645f, -0.910549f, 0.367765f, -0.875702f,
   0.102751f, -0.367658f, -0.463564f, 0.00153196f, -0.874926f, 0.929653f, 0.459152f, 0.612631f, -0.696051f,
   0.410036f, 0.459915f, 0.685132f, 0.235857f, 0.910896f, -0.0412238f, 0.054171f, -0.941227f, 0.215224f,
   -0.904861f, 0.185539f, -0.194706f, 0.808789f, -0.339738f, -0.378325f, 0.70989f, 0.468299f, -0.802747f,
   -0.319083f, -0.196521f, 0.970334f, 0.25919f, 0.663925f, -0.125761f, 0.582453f, -0.881076f, -0.72973f,
   0.0876478f, 0.860903f, 0.769798f, -0.220211f, -0.170885f, 0.713725f, -0.426483f, -0.784487f, 0.153352f,
   0.555204f, -0.715498f, 0.617354f, 0.496188f, -0.17995f, -0.0497684f, -0.311081f, -0.166402f, -0.952704f,
   0.051622f, 0.435783f, -0.527955f, 0.38973f, 0.559901f, 0.525501f, -0.756875f, -0.258964f, 0.856503f,
   0.532013f, -0.420841f, 0.967321f, -0.143786f, -0.924374f, 0.196653f, -0.968809f, 0.513448f, -0.738642f,
   -0.250866f, -0.565008f, 0.155594f, -0.588673f, 0.574042f, 0.496738f, -0.0893272f, -0.429463f, 0.70044f,
   -0.0999849f, 0.670024f, -0.139508f, -0.338008f, 0.901744f, -0.502254f, -0.286412f, -0.164259f, -0.00589371f,
   0.770586f, 0.126331f, 0.371001f, 0.935519f, -0.635262f, 0.135611f, -0.940671f, -0.592076f, -0.68447f,
   0.0951887f, -0.592019f, -0.577427f, -0.865412f, -0.613805f, 0.803043f, 0.564099f, -0.39482f, -0.155984f,
   0.979051f, 0.594241f, -0.225057f, -0.636119f, -0.550537f, 0.474766f, 0.0670141f, 0.329472f, -0.596338f,
   -0.0623523f, 0.132995f, -0.805072f, -0.445953f, -0.965377f, 0.127768f, 0.773879f, -0.85962f, -0.875958f,
   -0.493386f, -0.385871f, 0.79328f, -0.731853f, 0.89542f, -0.141091f, -0.843747f, 0.567334f, -0.112659f,
   -0.157636f, 0.403773f, -0.620359f, -0.74756f, -0.503881f, 0.315856f, -0.724989f, -0.354449f, 0.645029f,
   -0.972318f, 0.847415f, -0.247293f, 0.164137f, -0.477254f, -0.172582f, 0.375393f, 0.507442f, -0.657344f,
   -0.741592f, -0.682019f, -0.414483f, 0.715187f, -0.442246f, 0.376847f, 0.677779f, 0.629953f, -0.902771f,
   -0.854116f, -0.138042f, 0.499652f, -0.696091f, -0.175465f, -0.794968f, 0.522245f, 0.283572f, 0.469819f,
   0.0948274f, -0.800236f, 0.464648f, 0.0576595f, 0.038949f, -0.427001f, 0.894641f, -0.147727f, -0.0114098f,
   0.40495f, -0.483555f, 0.622736f, 0.760873f, -0.997745f, -0.785802f, -0.453497f, 0.967972f, -0.277754f,
   0.633599f, 0.710523f, -0.421174f, 0.998972f, -0.982482f, -0.872429f, 0.935388f, 0.366325f, -0.396888f,
   0.450846f, 0.84717f, 0.298028f, 0.831535f, 0.0722433f, 0.953355f, -0.533049f, -0.162882f, 0.163758f,
   0.560595f, -0.59966f, 0.802104f, -0.741726f, 0.857332f, 0.529727f, -0.0405177f, 0.112755f, -0.975824f,
   -0.232527f, -0.24467f, 0.457103f, 0.0876135f, 0.355111f, 0.179531f, -0.434472f, -0.784347f, -0.402533f,
   0.057541f, 0.810026f, -0.125382f, 0.902344f, -0.535312f, 0.0399954f, 0.233073f, -0.623447f, 0.958511f,
   0.00639474f, -0.679882f, 0.0790659f, -0.614876f, -0.501872f, -0.339625f, -0.698238f, 0.245166f, -0.576554f,
   0.887646f, 0.244024f, -0.572648f, -0.0526508f, 0.685447f, -0.117632f, -0.761956f, 0.840836f, 0.348531f,
   -0.670558f, 0.560047f, 0.419046f, -0.630359f, 0.553467f, -0.569617f, -0.490988f, 0.325722f, 0.921231f,
   0.884165f, 0.616011f, 0.594694f, 0.972902f, 0.399779f, 0.329042f, -0.764266f, 0.379393f, -0.68921f,
   -0.344626f, -0.097562f, -0.176869f, 0.0149344f, 0.692548f, 0.649795f, 0.137582f, 0.383956f, -0.719118f,
   0.694652f, 0.402503f, -0.5849f, -0.866093f, -0.121557f, 0.689953f, -0.397973f, -0.321879f, 0.0748543f,
   -0.934146f, 0.757382f, -0.637111f, 0.929531f, 0.455039f, -0.109972f, 0.598553f, -0.00921971f, -0.337852f,
   -0.692814f, 0.474436f, -0.102178f, -0.299422f, 0.236665f, 0.883008f, -0.724233f, 0.517349f, -0.910394f,
   0.173275f, 0.315035f, -0.980193f, 0.933607f, -0.327466f, 0.689187f, 0.223563f, -0.975296f, 0.7046f,
   0.0224042f, -0.531078f, 0.34089f, 0.604275f, -0.879452f, 0.52088f, 0.237137f, 0.848053f, -0.276448f,
   -0.592991f, -0.348802f, 0.112302f, 0.748835f, 0.896259f, -0.939266f, -0.189234f, 0.533631f, 0.323923f,
   0.737031f, 0.588107f, 0.138091f, 0.17416f, 0.151135f, 0.146229f, -0.438567f, 0.4982f, -0.161338f, 0.602722f,
   -0.997772f, -0.663456f, 0.0747519f, 0.929268f, 0.844336f, -0.803741f, 0.58706f, -0.347807f, 0.68648f,
   -0.914757f, -0.240175f, -0.666555f, -0.198301f, -0.694225f, -0.345168f, -0.0395932f, 0.289883f, -0.752425f,
   0.275475f, 0.485683f, 0.780465f, 0.790232f, -0.810475f, 0.758027f, -0.207396f, -0.973497f, 0.547203f,
   0.0139524f, -0.762494f, -0.841653f, 0.107478f, -0.84642f, 0.553916f, -0.690491f, -0.17762f, -0.942622f,
   0.636364f, 0.261143f, -0.687253f, 0.222471f, 0.111039f, 0.775731f, -0.0331696f, -0.325886f, -0.768171f,
   -0.83886f, -0.0455701f, -0.738002f, 0.336049f, 0.378831f, -0.99628f, -0.439122f, -0.426069f, 0.56223f,
   0.947077f, -0.704819f, -0.302501f, -0.0665605f, -0.301488f, 0.789032f, -0.216332f, -0.654522f, 0.152676f,
   0.853504f, -0.374663f, -0.00410563f, -0.551168f, -0.134369f, 0.435965f, 0.125214f, 0.859039f, 0.828424f,
   -0.207817f, 0.00542223f, 0.255695f, -0.156154f, 0.231101f, 0.421414f, -0.511748f, 0.753763f, -0.499045f,
   -0.26024f, 0.132566f, -0.564272f, -0.456005f, -0.961464f, -0.16984f, 0.265878f, 0.308314f, -0.460366f,
   -0.0486212f, -0.878744f, -0.588512f, -0.452418f, -0.480284f, 0.685756f, 0.515324f, -0.530612f, 0.429637f,
   0.101136f, 0.550935f, 0.387332f, -0.0366921f, 0.676956f, -0.778804f, 0.606455f, 0.730367f, 0.606859f,
   0.59914f, 0.0323113f, -0.531947f, 0.755581f, 0.262923f, 0.990242f, 0.976722f, -0.439991f, -0.0811486f,
   -0.0807913f, 0.939347f, 0.0632279f, 0.553093f, 0.411404f, -0.124347f, -0.136165f, -0.959233f, -0.619912f,
   0.185786f, -0.738866f, -0.919931f, 0.185369f, -0.3999f, 0.713647f, 0.0921651f, -0.3001f, 0.606923f,
   -0.336502f, 0.149248f, 0.329354f, -0.903224f, 0.228558f, 0.409017f, 0.597411f, 0.838132f, 0.800225f,
   -0.679005f, -0.849974f, 0.066663f, 0.435656f, 0.936607f, -0.0771584f, -0.211812f, 0.484105f, 0.940352f,
   -0.850672f, -0.992062f, 0.178693f, 0.994419f, 0.172109f, 0.429005f, -0.845299f, 0.155544f, 0.368904f,
   -0.0838963f, -0.123131f, 0.514225f, -0.463254f, -0.316715f, -0.218999f, -0.113225f, -0.181078f, -0.49629f,
   -0.774654f, 0.956039f, 0.640184f, 0.804682f, -0.0728759f, 0.333761f, -0.524985f, 0.132087f, 0.907606f,
   0.764773f, 0.855232f, 0.756395f, -0.279823f, -0.70013f, -0.522577f, -0.95987f, 0.180812f, 0.45117f,
   0.154243f, 0.267937f, 0.406582f, -0.137258f, -0.370685f, -0.0897717f, -0.201184f, 0.16377f, -0.187431f,
   0.486166f, 0.942996f, -0.26433f, -0.933307f, 0.329012f, 0.153509f, 0.964356f, -0.0324244f, -0.564532f,
   0.640186f, 0.0410044f, -0.939893f, 0.280686f, -0.256316f, -0.0724265f, 0.0296069f, -0.136661f, 0.262995f,
   0.156279f, -0.69113f, 0.453271f, -0.878359f, 0.656072f, -0.752054f, -0.528582f, 0.186816f, -0.204273f,
   -0.198698f, 0.843176f, 0.321241f, 0.835749f, -0.646054f, -0.981633f, 0.220718f, -0.445718f, 0.339949f,
   -0.0889146f, -0.562843f, -0.948627f, -0.864842f, -0.670193f, -0.470315f, 0.768155f, 0.168599f, 0.372232f,
   0.503568f, 0.241067f, 0.0384121f, 0.861864f, 0.723146f, 0.735475f, 0.78832f, -0.403295f, 0.111575f,
   0.888819f, 0.456458f, -0.861308f, -0.375725f, 0.0924894f, 0.0126309f, 0.550513f, 0.308125f, -0.662566f,
   0.221904f, 0.120679f, -0.505715f, -0.544765f, 0.5873f, -0.774288f, 0.235227f, -0.550015f, 0.0138385f,
   -0.64114f, -0.441786f, 0.313562f, 0.288163f, 0.587974f, 0.696802f, -0.743927f, 0.876665f, -0.347592f,
   0.563469f, 0.603839f, 0.31075f, -0.787441f, 0.381486f, 0.189887f, 0.857299f, -0.150132f, 0.79965f, 0.388627f,
   0.978384f, 0.984722f, -0.176776f, -0.939742f, 0.886053f, 0.42117f, 0.517951f, -0.363949f, 0.32082f,
   0.508184f, -0.652452f, -0.0113876f, 0.458137f, -0.523753f, -0.989305f, 0.218567f, -0.0866277f, -0.804653f,
   0.229887f, -0.791075f, -0.583133f, 0.0174403f, 0.746333f, -0.0597281f, -0.483113f, -0.594472f, 0.0833201f,
   -0.155518f, -0.803679f, -0.613321f, 0.902488f, -0.346171f, -0.478224f, 0.45257f, 0.0966891f, 0.559465f,
   -0.749715f, -0.895227f, 0.399409f, -0.657407f, -0.0252426f, 0.82075f, -0.840023f, -0.670942f, 0.0760187f,
   -0.401039f, 0.108451f, -0.579594f, -0.945201f, -0.492007f, 0.142416f, -0.519982f, -0.764514f, -0.32379f,
   -0.705026f, -0.558962f, 0.265189f, 0.0579748f, 0.629764f, -0.375703f, -0.916671f, -0.976436f, 0.552299f,
   -0.0888248f, 0.321525f, -0.452217f, 0.280738f, 0.141571f, 0.530024f, -0.496806f, 0.493166f, -0.034681f,
   0.740796f, -0.434634f, -0.371416f, 0.462175f, 0.100296f, -0.441395f, 0.28735f, 0.287906f, -0.525333f,
   -0.958905f, 0.63229f, -0.439815f, -0.209011f, -0.340195f, 0.768903f, 0.857426f, 0.580399f, -0.309656f,
   -0.427039f, 0.787087f, 0.789257f, -0.61095f, -0.716271f, 0.839248f, -0.114208f, -0.220958f, -0.00560474f,
   -0.540353f, 0.981056f, 0.505123f, -0.292023f, -0.731658f, 0.879887f, 0.94177f, -0.69709f, -0.538658f,
   0.361588f, -0.877064f, -0.860003f, 0.0400107f, -0.350923f, -0.13797f, -0.630015f, -0.475121f, -0.0465513f,
   0.00653064f, 0.653369f, -0.833781f, 0.578648f, -0.233113f
};

struct tile_offset { int X, Y, HalfX, HalfY; };

// Lower corners in quarters of a macro-cell and half-extents in eighths.
constexpr tile_offset glPavement[9][9] = {
   { { 1, 1, 2, 2 }, { 0, 3, 3, 1 }, { 3, 3, 1, 2 }, { 3, 2, 2, 1 }, { 3, 1, 1, 1 },
     { 3, -1, 1, 2 }, { 1, 0, 2, 1 }, { 0, 0, 1, 2 }, { -1, 2, 2, 1 } },
   { { 0, 3, 3, 1 }, { -1, 3, 1, 2 }, { 0, 4, 1, 2 }, { 1, 4, 2, 1 }, { 3, 3, 1, 2 },
     { 3, 2, 2, 1 }, { 3, 1, 1, 1 }, { 1, 1, 2, 2 }, { -1, 2, 2, 1 } },
   { { 3, 3, 1, 2 }, { 0, 3, 3, 1 }, { 1, 4, 2, 1 }, { 1, 5, 2, 2 }, { 3, 5, 1, 1 },
     { 4, 4, 1, 2 }, { 4, 3, 3, 1 }, { 3, 2, 2, 1 }, { 1, 1, 2, 2 } },
   { { 3, 2, 2, 1 }, { 1, 1, 2, 2 }, { 0, 3, 3, 1 }, { 3, 3, 1, 2 }, { 4, 3, 3, 1 },
     { 5, 1, 2, 2 }, { 4, 0, 1, 2 }, { 3, 1, 1, 1 }, { 4, 4, 1, 2 } },
   { { 3, 1, 1, 1 }, { 1, 1, 2, 2 }, { 3, 2, 2, 1 }, { 4, 1, 1, 2 }, { 3, -1, 1, 2 },
     { 1, 0, 2, 1 }, { 0, 3, 3, 1 }, { 4, 3, 3, 1 }, { 0, -1, 3, 1 } },
   { { 3, -1, 1, 2 }, { 1, 1, 2, 2 }, { 3, 1, 1, 1 }, { 4, 0, 1, 2 }, { 4, -1, 3, 1 },
     { 3, -2, 2, 1 }, { 1, -3, 2, 2 }, { 0, -1, 3, 1 }, { 1, 0, 2, 1 } },
   { { 1, 0, 2, 1 }, { 0, 0, 1, 2 }, { 1, 1, 2, 2 }, { 3, 1, 1, 1 }, { 3, -1, 1, 2 },
     { 0, -1, 3, 1 }, { -1, -2, 2, 1 }, { 3, -2, 2, 1 }, { 3, 2, 2, 1 } },
   { { 0, 0, 1, 2 }, { -1, 2, 2, 1 }, { 1, 1, 2, 2 }, { 1, 0, 2, 1 }, { 0, -1, 3, 1 },
     { -1, -1, 1, 2 }, { -1, 1, 1, 1 }, { -1, 3, 1, 2 }, { -1, -2, 2, 1 } },
   { { -1, 2, 2, 1 }, { -3, 1, 2, 2 }, { -4, 3, 3, 1 }, { -1, 3, 1, 2 }, { 0, 3, 3, 1 },
     { 1, 1, 2, 2 }, { 0, 0, 1, 2 }, { -1, 1, 1, 1 }, { -1, -1, 1, 2 } },
};

} // namespace pptbf::reference

namespace pptbf {

namespace {

enum class tiling { REGULAR, IRREGULAR, IRREGULAR_X, CROSS, BISQUARE, PAVEMENT };

struct preset {
   tiling Tiling;
   int Repeat;
   float Subdivision;
   bool Relax;
};

constexpr preset glPresets[PRESET_COUNT] = {
   { tiling::REGULAR,     1, 0,   false },
   { tiling::REGULAR,     1, .5f, false },
   { tiling::REGULAR,     1, 1,   true },
   { tiling::REGULAR,     1, .5f, true },
   { tiling::REGULAR,     2, 0,   false },
   { tiling::REGULAR,     3, 0,   false },
   { tiling::IRREGULAR,   1, 0,   false },
   { tiling::IRREGULAR,   1, .5f, false },
   { tiling::IRREGULAR_X, 1, 0,   false },
   { tiling::IRREGULAR_X, 1, .5f, false },
   { tiling::CROSS,       2, 0,   false },
   { tiling::CROSS,       2, .5f, false },
   { tiling::CROSS,       3, 0,   false },
   { tiling::CROSS,       3, .5f, false },
   { tiling::BISQUARE,    5, 0,   false },
   { tiling::BISQUARE,    5, .5f, false },
   { tiling::PAVEMENT,    4, 0,   false },
   { tiling::PAVEMENT,    4, .5f, false }
};

struct tile {
   position Centre, Half;
   position Shift{}; // Actual position is Centre + Shift; non-zero only when wrapped across a period boundary.
};
using pavement = std::array<tile, 9>;

int wrap(int Value, int Period)
{
   const int residue = Value % Period;
   return residue < 0 ? residue + Period : residue;
}

int wrap_period(int Value, int Period)
{
   return Period > 0 ? wrap(Value, Period) : Value;
}

int floor_div(int Numerator, int Denominator)
{
   const int q = Numerator / Denominator;
   const int r = Numerator % Denominator;
   return r < 0 ? q - 1 : q;
}

// Moves a position of Base + Offset / Denom lattice units into the first period, as a whole cell and a subcell
// numerator.  Without a period the terms are returned unchanged, so callers keep their own rounding order.

struct subcell { int Cell, Sub; float Shift; };

subcell wrap_subcell(int Base, int Offset, int Denom, int Period)
{
   if (Period <= 0) return { Base, Offset, 0 };
   const int num = Base * Denom + Offset;
   const int cell = floor_div(num, Denom);
   const int wrapped = wrap(cell, Period);
   return { wrapped, num - cell * Denom, float(cell - wrapped) };
}

void wrap_subcell_axis(int Base, int Offset, int Denom, int Period, float Half, float &Canonical, float &Shift)
{
   const auto [cell, sub, shift] = wrap_subcell(Base, Offset, Denom, Period);
   Canonical = float(cell) + float(sub) / float(Denom) + Half;
   Shift = shift;
}

// Wraps a lattice coordinate into [0, Period).  Rounding can land exactly on the period, which maps to zero.

template<class T> T wrap_coordinate(T Value, int Period)
{
   if (Period <= 0) return Value;
   const T period = T(Period);
   Value -= std::floor(Value / period) * period;
   return Value >= period ? T(0) : Value;
}

constexpr int phi(int X)
{
   return reference::glPermutation[X & 1023];
}

uint32_t seed(int X, int Y)
{
   const int z = phi(0);
   return phi(X + phi(Y + z)) + 32768u * phi(3 * X + phi(4 * Y + z));
}

float first_draw(int X, int Y)
{
   return random_stream{ seed(X, Y) }.next();
}

float length(float X, float Y)
{
   return std::sqrt(X * X + Y * Y);
}

pavement regular_tiles(pavement_key Key, const preset &Preset, int PeriodX, int PeriodY)
{
   const float rand_x = Preset.Tiling IS tiling::REGULAR ? 0 : .4f;
   const float rand_y = Preset.Tiling IS tiling::IRREGULAR ? .4f : 0;
   pavement result;
   size_t index = 0;
   float bottom = rand_y ? first_draw(3, wrap_period(Key.Y - 1, PeriodY) + 10) * rand_y : 0;
   for (int y = Key.Y - 1; y <= Key.Y + 1; ++y) {
      const int wy = wrap_period(y, PeriodY);
      const int wy1 = wrap_period(y + 1, PeriodY);
      const float shift_y = float(y - wy);
      const float row_shift = float(wrap(wy, Preset.Repeat)) / float(Preset.Repeat);
      const float top = rand_y ? first_draw(3, wy1 + 10) * rand_y : 0;
      float left = rand_x ? first_draw(wrap_period(Key.X - 1, PeriodX) + 5, wy + 10) * rand_x : 0;
      const float hy = .5f * (top + 1 - bottom);
      for (int x = Key.X - 1; x <= Key.X + 1; ++x) {
         const int wx = wrap_period(x, PeriodX);
         const int wx1 = wrap_period(x + 1, PeriodX);
         const float shift_x = float(x - wx);
         const float right = rand_x ? first_draw(wx1 + 5, wy + 10) * rand_x : 0;
         const float hx = .5f * (right + 1 - left);
         result[index++] = { { float(wx) + row_shift + left + hx, float(wy) + bottom + hy }, { hx, hy },
            { shift_x, shift_y } };
         left = right;
      }
      bottom = top;
   }
   return result;
}

pavement cross_tiles(pavement_key Key, int Repeat, int PeriodX, int PeriodY)
{
   const int period = 2 * Repeat;
   const int x = Key.Column, y = Key.Row;
   const int diagonal = wrap(x - y, period);
   const bool horizontal = diagonal < Repeat;
   const int start_x = horizontal ? x - diagonal : x;
   const int start_y = horizontal ? y : y - wrap(y - x - 1, period);
   const float long_half = .5f * Repeat, short_half = .5f;
   pavement result;
   size_t index = 0;
   auto add = [&](int LowerX, int LowerY, float Hx, float Hy) {
      // Unlike the other tilings, the half-extent is added before the division.
      const auto x = wrap_subcell(Key.X, start_x + LowerX, period, PeriodX);
      const auto y = wrap_subcell(Key.Y, start_y + LowerY, period, PeriodY);
      result[index++] = {
         { float(x.Cell) + (float(x.Sub) + Hx) / period, float(y.Cell) + (float(y.Sub) + Hy) / period },
         { Hx / period, Hy / period }, { x.Shift, y.Shift }
      };
   };
   for (int d = -1; d <= 1; ++d) {
      if (horizontal) {
         add(d, d, long_half, short_half);
         add(d - 1, d, short_half, long_half);
         add(d + Repeat, d + 1 - Repeat, short_half, long_half);
      }
      else {
         add(d, d, short_half, long_half);
         add(d, d - 1, long_half, short_half);
         add(d - Repeat, d + Repeat - 1, long_half, short_half);
      }
   }
   return result;
}

pavement bisquare_tiles(pavement_key Key, int PeriodX, int PeriodY)
{
   const int x = Key.Column, y = Key.Row;
   pavement result{};
   size_t index = 0;
   auto add = [&](int X, int Y, float Half) {
      const float half = Half / 5;
      // Round the lower corner before adding the half-extent as on the pinned driver.
      // Reassociating these terms can move a centre across a subdivision seed boundary.
      float cx, cy, sx, sy;
      wrap_subcell_axis(Key.X, X, 5, PeriodX, half, cx, sx);
      wrap_subcell_axis(Key.Y, Y, 5, PeriodY, half, cy, sy);
      result[index++] = { { cx, cy }, { half, half }, { sx, sy } };
   };
   for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) {
      const int left = -2 + 2 * i + j, bottom = 1 - i + 2 * j;
      if (x < left or x > left + 1 or y < bottom or y > bottom + 1) continue;

      for (int u = 0; u < 3; ++u) for (int v = 0; v < 3; ++v) {
         if (u IS 1 or v IS 1) add(left - 3 + 2 * u + v, bottom - 1 + 2 * v - u, 1);
      }
      add(left - 1, bottom, .5f);
      add(left, bottom + 2, .5f);
      add(left + 2, bottom + 1, .5f);
      add(left + 1, bottom - 1, .5f);
      return result;
   }

   // The complementary five subcells are the small squares in the bisquare layout.
   add(x, y, .5f);
   add(x - 2, y + 1, .5f);
   add(x + 1, y + 2, .5f);
   add(x - 1, y - 2, .5f);
   add(x + 2, y - 1, .5f);
   add(x - 2, y - 1, 1);
   add(x - 1, y + 1, 1);
   add(x + 1, y, 1);
   add(x, y - 2, 1);
   return result;
}

pavement added_tiles(pavement_key Key, int PeriodX, int PeriodY)
{
   constexpr uint8_t regions[4][4] = {
      { 7, 6, 6, 5 }, { 7, 0, 0, 4 }, { 8, 0, 0, 3 }, { 1, 1, 1, 2 }
   };
   const auto &row = reference::glPavement[regions[Key.Row][Key.Column]];
   pavement result;
   for (size_t i = 0; i < result.size(); ++i) {
      const auto &offset = row[i];
      const position half{ offset.HalfX * .125f, offset.HalfY * .125f };
      float cx, cy, sx, sy;
      wrap_subcell_axis(Key.X, offset.X, 4, PeriodX, half.X, cx, sx);
      wrap_subcell_axis(Key.Y, offset.Y, 4, PeriodY, half.Y, cy, sy);
      result[i] = { { cx, cy }, half, { sx, sy } };
   }
   return result;
}

pavement tiles(pavement_key Key, const preset &Preset, int PeriodX, int PeriodY)
{
   switch (Preset.Tiling) {
      case tiling::CROSS:    return cross_tiles(Key, Preset.Repeat, PeriodX, PeriodY);
      case tiling::BISQUARE: return bisquare_tiles(Key, PeriodX, PeriodY);
      case tiling::PAVEMENT: return added_tiles(Key, PeriodX, PeriodY);
      default:              return regular_tiles(Key, Preset, PeriodX, PeriodY);
   }
}

void populate(std::span<const tile> Tiles, float Probability, point_set &Points, std::span<position> Shifts)
{
   constexpr float jitter = .9f;
   for (const auto &tile : Tiles) {
      const auto [cx, cy] = tile.Centre;
      const auto [hx, hy] = tile.Half;
      random_stream rng{ seed(int(std::floor(cx * 15)) + 10, int(std::floor(cy * 10)) + 3) };
      const float subdivision = rng.next() * .5f + .5f;

      auto add = [&](position Centre, position Half) {
         const float x = Half.X * rng.next() * jitter;
         const float y = Half.Y * rng.next() * jitter;
         Shifts[Points.Count] = tile.Shift;
         Points.Cells[Points.Count++] = {
            { Centre.X + x, Centre.Y + y }, { Centre.X, Centre.Y }, { Half.X, Half.Y }, 0, 0
         };
      };

      if (subdivision >= Probability) {
         add(tile.Centre, tile.Half);
         continue;
      }

      float cut_x = 1, cut_y = 1;
      if (std::abs(hx - hy) < .1f) {
         cut_x = .5f + .2f * rng.next() * jitter;
         cut_y = .5f + .2f * rng.next() * jitter;
      }
      else if (hx > hy + .1f) cut_x = .4f + .2f * (rng.next() * .5f + .5f);
      else if (hy > hx + .1f) cut_y = .4f + .2f * (rng.next() * .5f + .5f);
      else {
         add(tile.Centre, tile.Half);
         continue;
      }

      for (int row = 0; row < (cut_y < 1 ? 2 : 1); ++row) {
         const float child_hy = hy * (row ? 1 - cut_y : cut_y);
         const float base_y = cy - hy + (row ? (cut_y * 2) * hy : 0);
         for (int col = 0; col < (cut_x < 1 ? 2 : 1); ++col) {
            const float child_hx = hx * (col ? 1 - cut_x : cut_x);
            const float base_x = cx - hx + (col ? (cut_x * 2) * hx : 0);
            add({ base_x + child_hx, base_y + child_hy }, { child_hx, child_hy });
         }
      }
   }
}

bool in_tile(position Q, const tile &Tile)
{
   return Q.X >= Tile.Centre.X - Tile.Half.X and Q.X <= Tile.Centre.X + Tile.Half.X and
      Q.Y >= Tile.Centre.Y - Tile.Half.Y and Q.Y <= Tile.Centre.Y + Tile.Half.Y;
}

// The reference stencils can omit different neighbours on either side of a subcell boundary. Recover each
// periodic motif from the tiles that own the subcells, then stamp whole motifs around the sample.

struct tile_motif {
   std::array<reference::tile_offset, MAX_MOTIF_TILES> Tiles{};
   size_t Count = 0;
   int Divisions = 0;
};

const tile_motif & periodic_motif(int Preset)
{
   static const auto glMotifs = [] {
      std::array<tile_motif, 4> motifs;
      for (size_t i = 0; i < motifs.size(); ++i) {
         const auto &preset = glPresets[10 + 2 * i];
         auto &motif = motifs[i];
         const int divisions = preset.Tiling IS tiling::CROSS ? 2 * preset.Repeat : preset.Repeat;
         motif.Divisions = divisions;
         for (int row = 0; row < divisions; ++row) {
            for (int col = 0; col < divisions; ++col) {
               const auto neighbours = tiles({ 0, 0, col, row }, preset, 0, 0);
               const position centre{ (col + .5f) / divisions, (row + .5f) / divisions };
               const auto tile = std::ranges::find_if(neighbours, [&](const auto &Tile) {
                  return in_tile(centre, Tile);
               });
               if (tile IS neighbours.end()) continue;
               const int x = int(std::lround((tile->Centre.X - tile->Half.X) * divisions));
               const int y = int(std::lround((tile->Centre.Y - tile->Half.Y) * divisions));
               if (x != col or y != row) continue;

               const int hx = int(std::lround(tile->Half.X * (2 * divisions)));
               const int hy = int(std::lround(tile->Half.Y * (2 * divisions)));
               // Bin by centre, so tiles outside the 3 x 3 neighbourhood are at least one unit away.
               motif.Tiles[motif.Count++] = {
                  x - ((2 * x + hx >= divisions) ? divisions : 0),
                  y - ((2 * y + hy >= divisions) ? divisions : 0), hx, hy
               };
            }
         }
      }
      return motifs;
   }();
   return glMotifs[(Preset - 10) / 2];
}

bool uses_periodic_motif(const point_parameters &P)
{
   return P.Preset >= 10 and (P.PeriodX > 0 or P.PeriodY > 0);
}

void populate_periodic(pavement_key Key, const point_parameters &P, const preset &Preset, point_set &Points,
   std::span<position> Shifts)
{
   const auto &motif = periodic_motif(P.Preset);
   std::array<tile, 9 * MAX_MOTIF_TILES> neighbours;
   size_t count = 0;
   for (int y = Key.Y - 1; y <= Key.Y + 1; ++y) {
      for (int x = Key.X - 1; x <= Key.X + 1; ++x) {
         for (const auto &offset : std::span(motif.Tiles).first(motif.Count)) {
            const position half{ offset.HalfX * .5f / motif.Divisions, offset.HalfY * .5f / motif.Divisions };
            position centre, shift;
            wrap_subcell_axis(x, offset.X, motif.Divisions, P.PeriodX, half.X, centre.X, shift.X);
            wrap_subcell_axis(y, offset.Y, motif.Divisions, P.PeriodY, half.Y, centre.Y, shift.Y);
            neighbours[count++] = { centre, half, shift };
         }
      }
   }
   populate(std::span(neighbours).first(count), Preset.Subdivision, Points, Shifts);
}

// Two distinct squared distances can round to the same float after sqrt.  Only close pairs need the roots
// to preserve first-in-pavement tie breaking, which is visible in CELL_ID and in the boundary march.

bool squared_less(float A, float B)
{
   if (A >= B) return false;
   constexpr float separation = 1 - 2 * std::numeric_limits<float>::epsilon();
   return A < B * separation or std::sqrt(A) < std::sqrt(B);
}

point relax_seed(size_t Index, std::span<const cell> Cells, float Top)
{
   const auto &cell = Cells[Index];
   const auto x = float(cell.Seed.X), y = float(cell.Seed.Y);
   std::array<size_t, 3> indices{};
   std::array<float, 3> distances{ 1e5f, 1e5f, 1e5f };
   for (size_t i = 0; i < Cells.size(); ++i) {
      if (i IS Index) continue;
      const float dx = x - float(Cells[i].Seed.X), dy = y - float(Cells[i].Seed.Y);
      const float d = dx * dx + dy * dy;
      if (d >= distances.back()) continue;
      for (size_t k = 0; k < indices.size(); ++k) {
         if (not squared_less(d, distances[k])) continue;
         for (size_t j = indices.size() - 1; j > k; --j) {
            distances[j] = distances[j - 1];
            indices[j] = indices[j - 1];
         }
         distances[k] = d;
         indices[k] = i;
         break;
      }
   }

   float dx = 0, dy = 0;
   for (size_t k = 0; k < indices.size(); ++k) {
      const auto &q = Cells[indices[k]].Seed;
      // Preserve the two rounded divisions for the three survivors.  A different last bit can change
      // the random streams seeded from the relaxed position.
      const float d = distances[k] > 0 ? std::sqrt(distances[k]) : 1;
      dx += (float(q.X) - x) / d / d;
      dy += (float(q.Y) - y) / d / d;
   }
   const float direction = length(dx, dy);
   const float norm = direction > 0 ? direction : 1;
   const float next_x = x - (dx / norm) * .05f;
   float next_y = y - (dy / norm) * .05f;
   const float cx = float(cell.Centre.X), cy = float(cell.Centre.Y);
   const float hx = float(cell.Half.X), hy = float(cell.Half.Y);
   next_y = std::max(next_y, cy - hy + .05f);
   // The reference tests the parent tile's top edge and then clamps to the child edge.
   if (next_y > Top) next_y = cy + hy - .05f;
   return { std::clamp(next_x, cx - hx + .05f, cx + hx - .05f), next_y };
}

void populate_relaxed(const pavement &Tiles, const preset &Preset, int PeriodX, int PeriodY, point_set &Points,
   std::span<position> Shifts)
{
   for (const auto &parent : Tiles) {
      point_set local;
      std::array<position, LOCAL_POINTS> local_shifts;
      const pavement_key key{ int(std::floor(parent.Centre.X)), int(std::floor(parent.Centre.Y)), 0, 0 };
      populate(regular_tiles(key, Preset, PeriodX, PeriodY), Preset.Subdivision, local, local_shifts);
      for (size_t k = 0; k < local.Count; ++k) {
         local.Cells[k].Seed.X += local_shifts[k].X;
         local.Cells[k].Seed.Y += local_shifts[k].Y;
         local.Cells[k].Centre.X += local_shifts[k].X;
         local.Cells[k].Centre.Y += local_shifts[k].Y;
      }
      std::array<point, LOCAL_POINTS> moved;
      for (int pass = 0; pass < 5; ++pass) {
         for (size_t k = 0; k < local.Count; ++k) {
            const auto &p = local.Cells[k].Seed;
            moved[k] = in_tile({ float(p.X), float(p.Y) }, parent) ?
               relax_seed(k, local.cells(), parent.Centre.Y + parent.Half.Y) : p;
         }
         for (size_t k = 0; k < local.Count; ++k) local.Cells[k].Seed = moved[k];
      }

      for (auto &cell : local.cells()) {
         if (in_tile({ float(cell.Seed.X), float(cell.Seed.Y) }, parent) and Points.Count < Shifts.size()) {
            Shifts[Points.Count] = parent.Shift;
            Points.Cells[Points.Count++] = cell;
         }
      }
   }
}

constexpr float INFINITE_DISTANCE = std::numeric_limits<float>::infinity();

// Distances used only for ranking can remain squared in the Euclidean case.  A strict cut-off preserves the
// first cell on ties, including when checking an earlier challenger against an owner.

struct distance_query {
   const cell_geometry &Cells;
   float Norm, InvNorm, Blend;
   bool Squared;

   distance_query(const cell_geometry &Cells, const window_parameters &W)
      : Cells(Cells), Norm(W.Norm), InvNorm(1 / W.Norm), Blend(W.TileBlend),
        Squared(Norm IS 2 and Blend IS 0) { }

   float seed_distance(position Q, uint32_t I) const {
      return feature_norm(std::abs(Q.X - Cells.SeedX[I]), std::abs(Q.Y - Cells.SeedY[I]), Norm, InvNorm);
   }

   float distance(position Q, uint32_t I, float Limit = INFINITE_DISTANCE) const {
      const float dx = Q.X - Cells.SeedX[I], dy = Q.Y - Cells.SeedY[I];
      if (Squared) return dx * dx + dy * dy;
      const float x = std::abs(dx), y = std::abs(dy);
      if (Blend < 1 and Norm != 1 and Norm != 2 and Norm != 3 and (1 - Blend) * std::max(x, y) > Limit) {
         return INFINITE_DISTANCE;
      }
      if (Blend IS 0) return feature_norm(x, y, Norm, InvNorm);
      const float mx = dx IS 0 ? 0 : float(x * (dx < 0 ? Cells.InvNegX[I] : Cells.InvPosX[I]));
      const float my = dy IS 0 ? 0 : float(y * (dy < 0 ? Cells.InvNegY[I] : Cells.InvPosY[I]));
      const float tile = std::max(mx, my);
      if (Blend IS 1) return tile;
      return (1 - Blend) * feature_norm(x, y, Norm, InvNorm) + Blend * tile;
   }

   bool less(float A, float B) const {
      return Squared ? squared_less(A, B) : A < B;
   }

#ifdef FILTER_SSE2
   bool vectorisable() const {
      return Blend IS 1 or Norm IS 1 or Norm IS 2 or Norm IS 3;
   }

   // Choose the extent on the side of the seed facing the sample.  Multiply in double precision
   // before rounding each ratio, including in the final partial group.
   static __m128 ratios(__m128 Delta, const double *Negative, const double *Positive) {
      auto pair = [](__m128d D, const double *Neg, const double *Pos) {
         const auto sign = _mm_cmplt_pd(D, _mm_setzero_pd());
         auto scale = _mm_or_pd(_mm_and_pd(sign, _mm_load_pd(Neg)), _mm_andnot_pd(sign, _mm_load_pd(Pos)));
         // A collapsed extent has an infinite reciprocal.  On the seed itself the ratio is zero.
         scale = _mm_andnot_pd(_mm_cmpeq_pd(D, _mm_setzero_pd()), scale);
         return _mm_cvtpd_ps(_mm_mul_pd(_mm_andnot_pd(_mm_set1_pd(-0.0), D), scale));
      };
      const auto low = pair(_mm_cvtps_pd(Delta), Negative, Positive);
      const auto high = pair(_mm_cvtps_pd(_mm_movehl_ps(Delta, Delta)), Negative + 2, Positive + 2);
      return _mm_movelh_ps(low, high);
   }

   __m128 distances(position Q, uint32_t I, bool KeepSquared = false) const {
      const auto dx = _mm_sub_ps(_mm_set1_ps(Q.X), _mm_load_ps(&Cells.SeedX[I]));
      const auto dy = _mm_sub_ps(_mm_set1_ps(Q.Y), _mm_load_ps(&Cells.SeedY[I]));
      __m128 tile = _mm_setzero_ps();
      if (Blend > 0) {
         const auto x = ratios(dx, &Cells.InvNegX[I], &Cells.InvPosX[I]);
         const auto y = ratios(dy, &Cells.InvNegY[I], &Cells.InvPosY[I]);
         tile = _mm_max_ps(x, y);
         if (Blend IS 1) return tile;
      }
      __m128 d;
      if (Norm IS 2) {
         d = _mm_add_ps(_mm_mul_ps(dx, dx), _mm_mul_ps(dy, dy));
         if (KeepSquared and Squared) return d;
         d = _mm_sqrt_ps(d);
      }
      else {
         const auto x = _mm_andnot_ps(_mm_set1_ps(-0.f), dx);
         const auto y = _mm_andnot_ps(_mm_set1_ps(-0.f), dy);
         d = Norm IS 1 ? _mm_add_ps(x, y) : _mm_max_ps(x, y);
      }
      if (Blend IS 0) return d;
      return _mm_add_ps(_mm_mul_ps(_mm_set1_ps(1 - Blend), d), _mm_mul_ps(_mm_set1_ps(Blend), tile));
   }

   // Use the rounded roots for ownership.  Find the first match in pavement order even when a
   // different lane has an equal minimum.  The caller can reuse the distances for window weights.
   uint32_t nearest(position Q, float *Distances) const {
      auto best = _mm_set1_ps(INFINITE_DISTANCE);
      for (uint32_t i = 0; i < Cells.Count; i += 4) {
         const auto d = distances(Q, i);
         _mm_store_ps(Distances + i, d);
         best = _mm_min_ps(best, d);
      }
      best = _mm_min_ps(best, _mm_shuffle_ps(best, best, _MM_SHUFFLE(1, 0, 3, 2)));
      best = _mm_min_ps(best, _mm_shuffle_ps(best, best, _MM_SHUFFLE(2, 3, 0, 1)));
      for (uint32_t i = 0; i < Cells.Count; i += 4) {
         const unsigned mask = _mm_movemask_ps(_mm_cmpeq_ps(_mm_load_ps(Distances + i), best));
         if (mask) return i + std::countr_zero(mask);
      }
      return 0;
   }
#endif

   uint32_t closest_point(position Q) const {
#ifdef FILTER_SSE2
      if (vectorisable()) {
         alignas(16) float values[PERIODIC_POINTS];
         return nearest(Q, values);
      }
#endif
      uint32_t owner = 0;
      float best = distance(Q, 0);
      for (uint32_t i = 1; i < Cells.Count; ++i) {
         const float d = distance(Q, i, best);
         if (less(d, best)) {
            best = d;
            owner = i;
         }
      }
      return owner;
   }

   bool is_owner(position Q, uint32_t Owner, uint32_t &Blocker) const {
#ifdef FILTER_SSE2
      if (vectorisable()) {
         // A scalar multiply-add can round differently from its SIMD counterpart.  Reuse the owner's
         // vector so neither its own lane nor a padded copy can beat it, even on FMA targets.
         const auto group = Owner & ~3u;
         const auto owners = distances(Q, group);
         alignas(16) float values[4];
         _mm_store_ps(values, owners);
         const auto limit = _mm_set1_ps(values[Owner - group]);
         auto blocks = [&](uint32_t I, __m128 D) {
            unsigned mask = _mm_movemask_ps(_mm_cmplt_ps(D, limit));
            if (I < Owner) {
               const unsigned earlier = (1u << std::min(Owner - I, 4u)) - 1;
               mask |= _mm_movemask_ps(_mm_cmpeq_ps(D, limit)) & earlier;
            }
            if (not mask) return false;
            Blocker = I + std::countr_zero(mask);
            return true;
         };
         const auto previous = Blocker & ~3u;
         if (blocks(group, owners)) return false;
         if (previous != group and blocks(previous, distances(Q, previous))) return false;
         for (uint32_t i = 0; i < Cells.Count; i += 4) {
            if (i != group and i != previous and blocks(i, distances(Q, i))) return false;
         }
         return true;
      }
#endif
      const float best = distance(Q, Owner);
      auto closer = [&](uint32_t I) {
         const float d = distance(Q, I, best);
         return I < Owner ? not less(best, d) : less(d, best);
      };
      if (Blocker != Owner and closer(Blocker)) return false;
      for (uint32_t i = 0; i < Cells.Count; ++i) {
         if (i != Owner and i != Blocker and closer(i)) {
            Blocker = i;
            return false;
         }
      }
      return true;
   }
};

struct neighbour {
   uint32_t Index;
   float Distance;
};

using neighbour_list = std::array<neighbour, NEIGHBOURS>;

size_t order_neighbours(position Q, const distance_query &Query, neighbour_list &List, float Limit)
{
   size_t count = 0;
   auto insert = [&](uint32_t I, float D) {
      if (D > Limit or (count IS NEIGHBOURS and not Query.less(D, Limit))) return;
      size_t j = std::min(count, List.size() - 1);
      while (j and Query.less(D, List[j - 1].Distance)) {
         List[j] = List[j - 1];
         --j;
      }
      List[j] = { I, D };
      if (count < NEIGHBOURS) ++count;
      if (count IS NEIGHBOURS) Limit = List.back().Distance;
   };
#ifdef FILTER_SSE2
   if (Query.vectorisable()) {
      for (uint32_t i = 0; i < Query.Cells.Count; i += 4) {
         const auto d = Query.distances(Q, i, true);
         if (not _mm_movemask_ps(_mm_cmple_ps(d, _mm_set1_ps(Limit)))) continue;
         alignas(16) float values[4];
         _mm_store_ps(values, d);
         for (uint32_t j = 0; j < 4 and i + j < Query.Cells.Count; ++j) insert(i + j, values[j]);
      }
      return count;
   }
#endif
   for (uint32_t i = 0; i < Query.Cells.Count; ++i) insert(i, Query.distance(Q, i, Limit));
   return count;
}

//********************************************************************************************************************

constexpr float TAU = 2 * std::numbers::pi_v<float>;
constexpr float NOISE_LIMIT = 0x1p22f;

position operator+(position A, position B) { return { A.X + B.X, A.Y + B.Y }; }
position operator-(position A, position B) { return { A.X - B.X, A.Y - B.Y }; }
position operator*(position P, float S) { return { P.X * S, P.Y * S }; }
position operator/(position P, float S) { return { P.X / S, P.Y / S }; }

float length(position P) { return std::sqrt(P.X * P.X + P.Y * P.Y); }
float cross(position A, position B) { return A.X * B.Y - A.Y * B.X; }

float direction_angle(position Unit)
{
   const float angle = std::acos(std::clamp(Unit.X, -1.f, 1.f));
   return Unit.Y < 0 ? TAU - angle : angle;
}

// A forward bisector meets the unit ray at |d|² / (2 * dot(axis, d)).  The owner and any
// coincident seeds have zero projection.  An unbounded ray falls back to the reference march.

float bisector_radius(position Axis, position Seed, const cell_geometry &Cells)
{
#ifdef FILTER_SSE2
   const auto infinity = _mm_set1_ps(INFINITE_DISTANCE);
   auto best = infinity;
   for (uint32_t i = 0; i < Cells.Count; i += 4) {
      const auto x = _mm_sub_ps(_mm_load_ps(&Cells.SeedX[i]), _mm_set1_ps(Seed.X));
      const auto y = _mm_sub_ps(_mm_load_ps(&Cells.SeedY[i]), _mm_set1_ps(Seed.Y));
      const auto dot = _mm_add_ps(_mm_mul_ps(x, _mm_set1_ps(Axis.X)), _mm_mul_ps(y, _mm_set1_ps(Axis.Y)));
      const auto forward = _mm_cmpgt_ps(dot, _mm_setzero_ps());
      const auto length2 = _mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y));
      const auto denom = _mm_or_ps(_mm_and_ps(forward, dot), _mm_andnot_ps(forward, _mm_set1_ps(1)));
      const auto ratio = _mm_div_ps(length2, denom);
      best = _mm_min_ps(best, _mm_or_ps(_mm_and_ps(forward, ratio), _mm_andnot_ps(forward, infinity)));
   }
   alignas(16) float values[4];
   _mm_store_ps(values, best);
   return .5f * *std::min_element(values, values + 4);
#else
   float best = INFINITE_DISTANCE;
   for (uint32_t i = 0; i < Cells.Count; ++i) {
      const float x = Cells.SeedX[i] - Seed.X, y = Cells.SeedY[i] - Seed.Y;
      const float dot = Axis.X * x + Axis.Y * y;
      if (dot > 0) best = std::min(best, (x * x + y * y) / dot);
   }
   return .5f * best;
#endif
}

float boundary_radius(position Axis, position Seed, const distance_query &Query, uint32_t Owner, bool Analytic)
{
   if (Analytic and Query.Squared) {
      const float radius = bisector_radius(Axis, Seed, Query.Cells);
      if (std::isfinite(radius)) return radius;
   }
   const auto start = Seed + Axis * .1f;

   // The reference marches along the rounded displacement.  A different ray can move the final
   // bisection by a whole step, especially when the lattice origin is far from zero.
   const auto offset = start - Seed;
   const float radius = length(offset);
   uint32_t blocker = Owner;
   position lo, hi;
   for (float step = .2f; ; step *= .5f) {
      const auto delta = offset * (step / radius);
      hi = start;
      int advances = 0;
      do {
         hi = hi + delta;
         ++advances;
      } while (advances < 100 and Query.is_owner(hi, Owner, blocker));
      lo = hi - delta;
      if (advances < 100 or step * .5f < .01f) break;
   }

   auto middle = (lo + hi) * .5f;
   for (int i = 0; i < 5; ++i) {
      if (Query.is_owner(middle, Owner, blocker)) lo = middle;
      else hi = middle;
      middle = (lo + hi) * .5f;
   }
   return length(Seed - middle);
}

float intercept(position Origin, position Ray, position A, position B)
{
   const auto edge = B - A;
   const float norm = length(edge);
   if (norm IS 0) return 0;
   const auto unit = edge / norm;
   const float denom = cross(Ray, unit);
   if (denom IS 0) return 0;
   return cross(A - Origin, unit) / denom;
}

float inside(float Distance, float Radius)
{
   if (Radius IS 0 or not std::isfinite(Radius)) return 0;
   return 1 - Distance / Radius;
}

} // namespace

//********************************************************************************************************************

// Signed and positive Gabor mixtures visit every contributing kernel.  Priority and maximum keep
// the scalar double path, since their early exits depend on the response of the preceding kernel.

double feature_evaluator::gabor(point Q, uint32_t Index, const feature_controls &Control) const
{
   const float norm = float(Params.Norm), inv_norm = float(InvNorm);
   const float rate = float(Control.StripeRate), curvature = float(Params.Curvature);
   const float stretch = float(Control.Stretch), decay = float(Control.Decay);
   double sum = 0;
   if (decay IS 0 and rate IS 0) {
      for (auto i = Offsets[Index]; i < Offsets[Index + 1]; ++i) {
         const auto &batch = Batches[i];
         if (Params.Mixture IS mixture::POSITIVE_GABOR) sum += batch.Count;
         else for (int k = 0; k < batch.Count; ++k) sum += batch.Weight[k];
      }
      return sum;
   }

   for (auto i = Offsets[Index]; i < Offsets[Index + 1]; ++i) {
      const auto &batch = Batches[i];
      alignas(16) float ax[4], ay[4], phase[4], distance[4];
#ifdef FILTER_SSE2
      auto displacement = [](double Value, const double *Centre) {
         const auto q = _mm_set1_pd(Value);
         const auto lo = _mm_cvtpd_ps(_mm_sub_pd(q, _mm_load_pd(Centre)));
         const auto hi = _mm_cvtpd_ps(_mm_sub_pd(q, _mm_load_pd(Centre + 2)));
         return _mm_movelh_ps(lo, hi);
      };
      const auto dx = displacement(Q.X, batch.CentreX), dy = displacement(Q.Y, batch.CentreY);
      auto project = [&](const float *X, const float *Y) {
         return _mm_add_ps(_mm_mul_ps(dx, _mm_load_ps(X)), _mm_mul_ps(dy, _mm_load_ps(Y)));
      };
      const auto x = project(batch.XX, batch.XY);
      const auto y = _mm_mul_ps(project(batch.YX, batch.YY), _mm_set1_ps(stretch));
      const auto u = _mm_andnot_ps(_mm_set1_ps(-0.f), x), v = _mm_andnot_ps(_mm_set1_ps(-0.f), y);
      if (decay > 0) {
         if (norm IS 1) _mm_store_ps(distance, _mm_add_ps(u, v));
         else if (norm IS 2) _mm_store_ps(distance, _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(x, x), _mm_mul_ps(y, y))));
         else if (norm IS 3) _mm_store_ps(distance, _mm_max_ps(u, v));
         else {
            _mm_store_ps(ax, u);
            _mm_store_ps(ay, v);
         }
      }
      if (rate > 0) {
         const auto bend = _mm_mul_ps(x, _mm_set1_ps(curvature));
         const auto radius = curvature IS 0 ? v : _mm_sqrt_ps(_mm_add_ps(_mm_mul_ps(bend, bend), _mm_mul_ps(y, y)));
         _mm_store_ps(phase, _mm_add_ps(_mm_mul_ps(_mm_set1_ps(rate), radius), _mm_load_ps(batch.Phase)));
      }
#else
      for (int k = 0; k < batch.Count; ++k) {
         const float dx = float(Q.X - batch.CentreX[k]), dy = float(Q.Y - batch.CentreY[k]);
         const float x = dx * batch.XX[k] + dy * batch.XY[k];
         const float y = (dx * batch.YX[k] + dy * batch.YY[k]) * stretch;
         ax[k] = std::abs(x);
         ay[k] = std::abs(y);
         if (decay > 0 and (norm IS 1 or norm IS 2 or norm IS 3)) {
            distance[k] = feature_norm(ax[k], ay[k], norm, inv_norm);
         }
         if (rate > 0) {
            const float bend = x * curvature;
            phase[k] = rate * (curvature IS 0 ? ay[k] : std::sqrt(bend * bend + y * y)) + batch.Phase[k];
         }
      }
#endif
      for (int k = 0; k < batch.Count; ++k) {
         float envelope = 0;
         if (decay > 0) {
            const float scale = decay * batch.DecayScale[k];
            if (norm != 1 and norm != 2 and norm != 3) {
               const float major = std::max(ax[k], ay[k]);
               if (major * scale > 38) continue;
               const float ratio = major > 0 ? std::min(ax[k], ay[k]) / major : 0;
               const float power = major * std::pow(1 + std::pow(ratio, norm), inv_norm);
               distance[k] = norm < 2 ? power : (norm - 2) * major + (3 - norm) * power;
            }
            envelope = distance[k] * scale;
            if (envelope > 38) continue;
         }
         const float crest = rate > 0 ? std::pow(.5f + .5f * std::cos(phase[k]), float(StripePower)) : 1.f;
         const float response = decay > 0 ? crest * std::exp(-envelope) : crest;
         sum += Params.Mixture IS mixture::SIGNED_GABOR ? response * batch.Weight[k] : response;
      }
   }
   return sum;
}

//********************************************************************************************************************

bool valid_position(position Q)
{
   return std::abs(Q.X) <= COORDINATE_LIMIT and std::abs(Q.Y) <= COORDINATE_LIMIT;
}

bool valid_period(int Preset, int PeriodX, int PeriodY)
{
   if (Preset < 0 or Preset >= PRESET_COUNT) return false;
   if (PeriodX < 0 or PeriodX > MAX_PERIOD or PeriodY < 0 or PeriodY > MAX_PERIOD) return false;
   const auto &preset = glPresets[Preset];
   if (preset.Tiling IS tiling::REGULAR and preset.Repeat > 1 and PeriodY > 0 and (PeriodY % preset.Repeat) != 0) {
      return false;
   }
   return true;
}

pavement_key local_pavement(position Q, int Preset)
{
   const int x = int(std::floor(Q.X)), y = int(std::floor(Q.Y));
   const auto &preset = glPresets[Preset];
   const int divisions = preset.Tiling IS tiling::CROSS ? 2 * preset.Repeat : (Preset >= 14 ? preset.Repeat : 1);
   // Just below a negative integer boundary the local float coordinate can round up to one.
   return { x, y, std::min(divisions - 1, int((Q.X - float(x)) * divisions)),
      std::min(divisions - 1, int((Q.Y - float(y)) * divisions)) };
}

static void generate_points(pavement_key Key, const point_parameters &P, point_set &Result)
{
   Result.Count = 0;
   std::array<position, PERIODIC_POINTS> shifts;
   const auto &preset = glPresets[P.Preset];
   if (uses_periodic_motif(P)) populate_periodic(Key, P, preset, Result, shifts);
   else {
      const auto pavement = tiles(Key, preset, P.PeriodX, P.PeriodY);
      if (preset.Relax) {
         populate_relaxed(pavement, preset, P.PeriodX, P.PeriodY, Result, std::span(shifts).first(LOCAL_POINTS));
      }
      else populate(pavement, preset.Subdivision, Result, shifts);
   }

   for (size_t i = 0; i < Result.Count; ++i) {
      auto &cell = Result.Cells[i];
      const float x = float(cell.Seed.X) * P.Jitter + float(cell.Centre.X) * (1 - P.Jitter);
      const float y = float(cell.Seed.Y) * P.Jitter + float(cell.Centre.Y) * (1 - P.Jitter);
      cell.WindowState = seed(int(x * 12 + 7), int(y * 12 + 1));
      cell.FeatureState = seed(int(x * 15 + 2), int(y * 15 + 5));
      cell.Seed = { double(x) + shifts[i].X, double(y) + shifts[i].Y };
      cell.Centre = { cell.Centre.X + shifts[i].X, cell.Centre.Y + shifts[i].Y };
   }
}

void cell_geometry::prepare(std::span<const cell> Cells, float Sector, bool Tiles)
{
   Count = uint32_t(Cells.size());
   HasExtents = Tiles;
   auto inverse = [](float D) { return D != 0 ? 1.0 / D : INFINITE_DISTANCE; };
   for (uint32_t i = 0; i < Count; ++i) {
      const auto &c = Cells[i];
      const float x = float(c.Seed.X), y = float(c.Seed.Y);
      SeedX[i] = x;
      SeedY[i] = y;
      Rotation[i] = Sector * (.5f * random_stream{ c.WindowState }.next() + .5f);
      if (Tiles) {
         const float cx = float(c.Centre.X), cy = float(c.Centre.Y);
         const float hx = float(c.Half.X), hy = float(c.Half.Y);
         InvNegX[i] = inverse(x - cx + hx);
         InvPosX[i] = inverse(cx + hx - x);
         InvNegY[i] = inverse(y - cy + hy);
         InvPosY[i] = inverse(cy + hy - y);
      }
   }
#ifdef FILTER_SSE2
   // Duplicate the last cell so padding can never win a first-match tie or introduce a new blocker.
   static_assert(PERIODIC_POINTS % 4 IS 0);
   for (uint32_t i = Count; i % 4; ++i) {
      SeedX[i] = SeedX[i - 1];
      SeedY[i] = SeedY[i - 1];
      if (Tiles) {
         InvNegX[i] = InvNegX[i - 1];
         InvPosX[i] = InvPosX[i - 1];
         InvNegY[i] = InvNegY[i - 1];
         InvPosY[i] = InvPosY[i - 1];
      }
   }
#endif
}

// Both channels share a lattice square.  Preserve the fractional rounding of the two shifted float coordinates.

static position value_noise_pair(position Q, int PeriodX = 0, int PeriodY = 0, int OffsetX = 2, int OffsetY = 5)
{
   auto smooth = [](float F) { return F * F * (3 - 2 * F); };
   auto interpolate = [](int X, int Y, int PX, int PY, float SX, float SY) {
      auto noise = [](int A, int B) { return reference::glNoise[(A + 3 * B + 5 * phi(0)) & 1023]; };
      // A periodic phase lies in [0, period] after rounding and its offset is already reduced.
      if (PX and X >= PX) X -= PX;
      if (PY and Y >= PY) Y -= PY;
      const int x0 = phi(X), x1 = phi(PX and X + 1 IS PX ? 0 : X + 1);
      const int y0 = phi(Y), y1 = phi(PY and Y + 1 IS PY ? 0 : Y + 1);
      const float left = noise(x0, y0) * (1 - SY) + noise(x0, y1) * SY;
      const float right = noise(x1, y0) * (1 - SY) + noise(x1, y1) * SY;
      return left * (1 - SX) + right * SX;
   };
   const int x = int(std::floor(Q.X)), y = int(std::floor(Q.Y));
   const float fx = Q.X - float(x), fy = Q.Y - float(y);
   const float sx = smooth(fx), sy = smooth(fy);
   const float shifted_x = (Q.X + 2) - float(x + 2), shifted_y = (Q.Y + 5) - float(y + 5);
   return { interpolate(x + OffsetX, y, PeriodX, PeriodY, smooth(shifted_x), sy),
      interpolate(x, y + OffsetY, PeriodX, PeriodY, sx, smooth(shifted_y)) };
}

//********************************************************************************************************************

float window_footprint(window_shape Shape, int Preset)
{
   const float radius = Shape IS window_shape::NORMALISED_EXPONENTIAL ? 1.5f : 1.f;
   return Preset >= 10 ? .4f * radius : radius;
}

float window_constants::regular(window_shape Shape, float Distance) const
{
   if (Distance > Footprint) return 0;
   if (Shape IS window_shape::BOX) return 1;
   if (Shape IS window_shape::TRIANGLE) return std::clamp(1 - float(Distance * InvFootprint), 0.f, 1.f);
   return std::clamp(float((std::exp(-2 * Distance) - Edge) * InvDenom), 0.f, 1.f);
}

float window_constants::profile(float Value, float Decay) const
{
   if (Value <= 0) return 0;
   if (Value >= 1) return 1;
   if (Decay IS 0) return Value;
   const float envelope = std::exp((Value - 1) * Decay);
   // Subtracting two nearly equal exponentials loses precision at the outside of a cell.
   if (Value * Decay < 2) return float(envelope * std::expm1(-Value * Decay) * InvExpm1NegDecay);
   return float((ExpNegDecay - envelope) * InvExpm1NegDecay);
}

static float owner_window(position Q, const distance_query &Query, uint32_t Owner, const window_parameters &P,
   const window_constants &Window, float Rotation, std::span<position> Vertices, bool Analytic)
{
   const auto &cells = Query.Cells;
   const position seed{ cells.SeedX[Owner], cells.SeedY[Owner] };
   const auto delta = Q - seed;
   const float distance = length(delta);
   if (distance < .0001f) return 1; // Centre guard from the later parent revision.

   const auto direction = delta / distance;
   const float angle = direction_angle(direction);
   const float relative = angle - Rotation;
   const int index = int(float((relative < 0 ? relative + TAU : relative) * Window.InvSector));
   const float start_angle = Window.Sector * float(index);
   auto vertex = [&](int Step) {
      const int i = (index + Step) & (Window.Sectors - 1);
      // Adjacent sectors usually produce the same angle.  When float addition rounds differently,
      // trace the reference angle without polluting the shared slot or depending on traversal order.
      const float theta = start_angle + Step * Window.Sector + Rotation;
      const bool shared = theta IS Window.Sector * float(i) + Rotation;
      position *slot = Vertices.empty() or not shared ? nullptr : &Vertices[i];
      if (slot and not std::isnan(slot->X)) return *slot;
      const position axis{ std::cos(theta), std::sin(theta) };
      const auto result = seed + axis * boundary_radius(axis, seed, Query, Owner, Analytic);
      if (slot) *slot = result;
      return result;
   };
   const auto start = vertex(0);
   const auto end = vertex(1);
   const float linear = inside(distance, intercept(seed, direction, start, end));
   if (P.Smoothness IS 0) return std::clamp(linear, 0.f, 1.f);

   const auto middle = (start + end) * .5f;
   const auto mid_delta = middle - seed;
   if (mid_delta.X IS 0 and mid_delta.Y IS 0) return std::clamp(linear, 0.f, 1.f);
   bool second = cross(mid_delta, delta) > 0;
   if (Window.Sectors IS 2) second = angle > direction_angle(mid_delta / length(mid_delta));

   position a, b, control;
   if (second) {
      a = middle;
      control = end;
      b = (vertex(2) + end) * .5f;
   }
   else {
      a = (vertex(-1) + start) * .5f;
      control = start;
      b = middle;
   }

   const auto chord_point = seed + direction * intercept(seed, direction, a, b);
   const float chord = inside(distance, length(chord_point - seed));
   float value;
   if (P.Smoothness <= 1) value = (1 - P.Smoothness) * linear + P.Smoothness * chord;
   else {
      const float chord_length = length(b - a);
      const float t = chord_length > 0 ? length(chord_point - a) / chord_length : 0;
      const auto spline = (a * (1 - t) + control * t) * (1 - t) + (control * (1 - t) + b * t) * t;
      const float smooth = inside(distance, length(spline - seed));
      value = (2 - P.Smoothness) * chord + (P.Smoothness - 1) * smooth;
   }
   return std::clamp(value, 0.f, 1.f);
}

//********************************************************************************************************************

// Checks everything initialise() requires except memory.  The feature parameters are checked with the footprint that
// the window shape and preset give them.

bool valid_raster_parameters(const raster_parameters &P, raster_domain Raster)
{
   // valid_period() also checks the preset range.
   if (Raster.Width <= 0 or Raster.Height <= 0 or not (P.Points.Jitter >= 0 and P.Points.Jitter <= 1) or
       not valid_period(P.Points.Preset, P.Points.PeriodX, P.Points.PeriodY)) return false;
   const int last_pixel = std::numeric_limits<int>::max();
   if (int64_t(Raster.X) + Raster.Width - 1 > last_pixel or
       int64_t(Raster.Y) + Raster.Height - 1 > last_pixel) return false;

   const auto &w = P.Window;
   if (w.Shape < window_shape::NORMALISED_EXPONENTIAL or w.Shape > window_shape::BOX or
       not (w.Norm >= 1 and w.Norm <= 3) or not (w.TileBlend >= 0 and w.TileBlend <= 1) or
       not (w.Blend >= 0 and w.Blend <= 1) or not (w.Arity >= 1 and w.Arity <= 10) or
       not (w.Smoothness >= 0 and w.Smoothness <= 2) or not (w.Decay >= 0 and std::isfinite(w.Decay))) return false;

   const auto &t = P.Transform;
   if (t.Resolution <= 0 or not std::isfinite(t.ShiftX) or not std::isfinite(t.ShiftY) or
       not std::isfinite(t.Rotation) or not (t.RescaleX > 0 and std::isfinite(t.RescaleX)) or
       not std::isfinite(t.Turbulence) or not std::isfinite(t.Gain) or
       not std::isfinite(t.NoiseFrequency)) return false;

   auto f = P.Feature;
   f.Footprint = window_footprint(w.Shape, P.Points.Preset);
   if (not valid_feature_parameters(f)) return false;

   const bool periodic = P.Points.PeriodX > 0 or P.Points.PeriodY > 0;
   return not (periodic and (std::abs(std::sin(t.Rotation)) > 1e-5f or std::cos(t.Rotation) < 0.99999f));
}

//********************************************************************************************************************

static window_constants prepare_window(const window_parameters &W, float Footprint)
{
   const float edge = std::exp(-2 * Footprint);
   const int sectors = 1 << int(W.Arity + .5f);
   return { Footprint, edge, 1.0 / Footprint, 1.0 / (1 - edge), W.Decay > 0 ? 1.0 / std::expm1(-W.Decay) : 0,
      std::exp(-W.Decay), sectors, TAU / sectors, double(sectors) / TAU };
}

bool raster_sampler::initialise(const raster_parameters &P, raster_domain Raster, orientation_field Orientation)
{
   Initialised = false;
   Pavements.reset();
   Kernels.reset();
   Batches.reset();
   Vertices.reset();
   Slots.reset();
   SlotCount = 0;
   if (not valid_raster_parameters(P, Raster)) return false;

   Params = P;
   Domain = Raster;
   Field = Orientation;
   Window = prepare_window(P.Window, window_footprint(P.Window.Shape, P.Points.Preset));
   Params.Feature.Footprint = Window.Footprint;
   const int children = glPresets[P.Points.Preset].Subdivision > 0 ? 4 : 1;
   PointsPerPavement = 9 * children;
   if (uses_periodic_motif(P.Points)) PointsPerPavement *= periodic_motif(P.Points.Preset).Count;
   const bool packed = P.Feature.packed();
   const auto slots = packed ? (P.Feature.MaxKernels + 3) / 4 : P.Feature.MaxKernels;
   KernelsPerPavement = uses_kernels(P.Feature.Mixture) ? PointsPerPavement * slots : 0;

   // Each evaluator points into its own slot and kernel slice.  Keep a power of two for direct mapping.
   constexpr size_t budget = 1024 * 1024;
   const size_t bytes = sizeof(pavement_slot) + KernelsPerPavement * (packed ? sizeof(gabor_batch) : sizeof(kernel));
   PavementCount = 1;
   while (PavementCount < 32 and 2 * PavementCount * bytes <= budget) PavementCount *= 2;
   Pavements.reset(new (std::nothrow) pavement_slot[PavementCount]);
   if (not Pavements) return false;
   if (packed and KernelsPerPavement) {
      Batches.reset(new (std::nothrow) gabor_batch[PavementCount * KernelsPerPavement]);
      if (not Batches) return false;
   }
   else if (KernelsPerPavement) {
      Kernels.reset(new (std::nothrow) kernel[PavementCount * KernelsPerPavement]);
      if (not Kernels) return false;
   }

   const size_t slot_bytes = PointsPerPavement * Window.Sectors * sizeof(position);
   if (Window.Sectors <= MAX_CACHED_SECTORS and slot_bytes <= VERTEX_CACHE_BYTES) {
      SlotCount = 1;
      while (SlotCount < MAX_VERTEX_SLOTS and 2 * SlotCount * slot_bytes <= VERTEX_CACHE_BYTES) SlotCount *= 2;
   }

   const auto &t = P.Transform;
   const int px = P.Points.PeriodX, py = P.Points.PeriodY;
   const bool periodic = px > 0 or py > 0;
   Zoom = float(Raster.Width) / float(t.Resolution);
   Cos = periodic ? 1.f : std::cos(-t.Rotation);
   Sin = periodic ? 0.f : std::sin(-t.Rotation);
   InvWidth = 1.0 / float(Raster.Width);
   InvHeight = 1.0 / float(Raster.Height);
   InvResolution = 1.0 / t.Resolution;
   InvRescaleX = 1.0 / t.RescaleX;
   const auto extent = Domain.extent();
   const double zoom_x = extent.X / t.Resolution, zoom_y = extent.Y / t.Resolution;
   ShiftZoomX = t.ShiftX * zoom_x;
   ShiftZoomY = t.ShiftY * zoom_y;
   InvPeriodScaleX = px > 0 ? 1.0 / (double(t.RescaleX) * px) : 0;
   InvPeriodY = py > 0 ? 1.0 / py : 0;
   ValidNoise = true;
   if (t.Turbulence != 0) {
      auto period = [&](double Raw) {
         if (Raw <= 0) return 0;
         if (Raw > NOISE_LIMIT) {
            ValidNoise = false;
            return 0;
         }
         return std::max(2, int(std::lround(Raw)));
      };
      float scale = .5f, amplitude = t.Turbulence;
      for (auto &octave : Octaves) {
         const double freq = double(scale) * t.NoiseFrequency;
         const int nx = period(freq * px * t.RescaleX), ny = period(freq * py);
         octave = { nx, ny, wrap_period(2, nx), wrap_period(5, ny), scale, amplitude,
            amplitude * (Domain.Metric ? 1.0 : zoom_x), amplitude * (Domain.Metric ? 1.0 : zoom_y) };
         scale *= 2;
         amplitude *= t.Gain;
      }
   }
   Initialised = true;
   return true;
}

bool raster_sampler::map_pixel(int X, int Y, position &Q) const
{
   if (not Initialised) return false;
   const int64_t x = int64_t(X) - Domain.X, y = int64_t(Y) - Domain.Y;
   if (x < 0 or x >= Domain.Width or y < 0 or y >= Domain.Height) return false;
   return map_raster(double(x), double(y), Q);
}

bool raster_sampler::map_raster(double X, double Y, position &Q) const
{
   if (not Initialised or not ValidNoise) return false;
   const auto &t = Params.Transform;
   const int px = Params.Points.PeriodX, py = Params.Points.PeriodY;
   if (px <= 0 and py <= 0 and not Domain.Metric) {
      position warped{ float(float(X) * InvWidth) + t.ShiftX, float(float(Y) * InvHeight) + t.ShiftY };
      if (t.Turbulence != 0) {
         const position base{ t.NoiseFrequency * warped.X * Zoom, t.NoiseFrequency * warped.Y * Zoom };
         if (not (std::abs(base.X) <= NOISE_LIMIT / 4 and std::abs(base.Y) <= NOISE_LIMIT / 4)) return false;
         for (const auto &octave : Octaves) {
            warped = warped + value_noise_pair(base * octave.Scale) * octave.Amplitude;
         }
      }
      Q = { 100 + float((warped.X * Cos + warped.Y * Sin) * InvRescaleX) * Zoom,
         100 + (-warped.X * Sin + warped.Y * Cos) * Zoom };
      return valid_position(Q);
   }

   const double ix = X * InvResolution + ShiftZoomX, iy = Y * InvResolution + ShiftZoomY;
   double wx = ix, wy = iy;
   if (t.Turbulence != 0) {
      auto phase = [](double V) { return V - std::floor(V); };
      const double u = Octaves[0].PeriodX ? phase(ix * InvPeriodScaleX) : ix * t.NoiseFrequency;
      const double v = Octaves[0].PeriodY ? phase(iy * InvPeriodY) : iy * t.NoiseFrequency;
      if (not (std::abs(u) <= NOISE_LIMIT / 4 and std::abs(v) <= NOISE_LIMIT / 4)) return false;
      for (const auto &octave : Octaves) {
         const position uv{ float(u * (octave.PeriodX ? octave.PeriodX : octave.Scale)),
            float(v * (octave.PeriodY ? octave.PeriodY : octave.Scale)) };
         const auto noise = value_noise_pair(uv, octave.PeriodX, octave.PeriodY, octave.OffsetX, octave.OffsetY);
         wx += octave.WarpX * noise.X;
         wy += octave.WarpY * noise.Y;
      }
   }

   // Rotation follows the shift and turbulence, as in the reference mapping.  Cos and Sin give no rotation for a
   // periodic pattern.

   if (Domain.Metric) {
      const double rx = wx * Cos + wy * Sin;
      wy = -wx * Sin + wy * Cos;
      wx = rx;
   }

   const double qx = wrap_coordinate(100.0 + wx * InvRescaleX, px);
   const double qy = wrap_coordinate(100.0 + wy, py);
   Q = { float(qx), float(qy) };
   return valid_position(Q);
}

bool raster_sampler::sample_pixel(int X, int Y, float &Value)
{
   position q;
   return map_pixel(X, Y, q) and sample_lattice(q, Value);
}

// Multiplicative mixing across rows and subcells, keeping consecutive columns in distinct slots.

static uint32_t pavement_hash(pavement_key Key)
{
   uint32_t hash = uint32_t(Key.Y) * 0x9e3779b9u + uint32_t(Key.Row) * 0x85ebca6bu;
   hash ^= hash >> 16;
   return hash + uint32_t(Key.X) * 0xc2b2ae35u + uint32_t(Key.Column) * 0x27d4eb2fu;
}

raster_sampler::pavement_slot * raster_sampler::lookup(pavement_key Key, uint32_t Hash)
{
   const size_t index = Hash & (PavementCount - 1);
   auto &slot = Pavements[index];
   if (slot.Points.Count and slot.Key IS Key) return &slot;

   generate_points(Key, Params.Points, slot.Points);
   if (not slot.Points.Count) return nullptr;
   auto allocate = [&](size_t Count, auto *&Data) {
      using type = std::remove_reference_t<decltype(Data)>;
      if constexpr (std::is_same_v<type, uint32_t *>) {
         Data = slot.Offsets.data();
         return Count <= slot.Offsets.size();
      }
      else {
         if (Count > KernelsPerPavement) return false;
         if constexpr (std::is_same_v<type, gabor_batch *>) Data = Batches.get() + index * KernelsPerPavement;
         else Data = Kernels.get() + index * KernelsPerPavement;
         return true;
      }
   };
   if (not slot.Features.build(Params.Feature, slot.Points.cells(), allocate, Field)) {
      slot.Points.Count = 0;
      return nullptr;
   }
   slot.Geometry.prepare(slot.Points.cells(), Window.Sector, Params.Window.TileBlend > 0);
   slot.Key = Key;
   return &slot;
}

//********************************************************************************************************************

bool raster_sampler::sample_lattice(position Q, float &Value, const sample_controls *Controls, diagnostic Diagnostic)
{
   if (not Initialised or not std::isfinite(Q.X) or not std::isfinite(Q.Y)) return false;
   Q = { wrap_coordinate(Q.X, Params.Points.PeriodX), wrap_coordinate(Q.Y, Params.Points.PeriodY) };
   if (not valid_position(Q)) return false;
   pavement_key key;
   if (uses_periodic_motif(Params.Points)) {
      const int px = Params.Points.PeriodX, py = Params.Points.PeriodY;
      // Centre the neighbourhood on the nearest lattice corner, sharing it across the wrap.
      if (px > 0 and Q.X >= px - .5f) Q.X -= px;
      if (py > 0 and Q.Y >= py - .5f) Q.Y -= py;
      key = { int(std::floor(Q.X + .5f)), int(std::floor(Q.Y + .5f)), 0, 0 };
   }
   else key = local_pavement(Q, Params.Points.Preset);
   const auto hash = pavement_hash(key);
   auto slot = lookup(key, hash);
   if (not slot) return false;
   const auto &w = Controls ? Controls->Window : Params.Window;
   const auto &points = slot->Points;
   auto &cells = slot->Geometry;
   if (w.TileBlend > 0 and not cells.HasExtents) cells.prepare(points.cells(), Window.Sector, true);
   const distance_query query(cells, w);
   auto cellular = [&](uint32_t Owner) {
      if (w.Arity != Params.Window.Arity) {
         const auto window = prepare_window(w, Window.Footprint);
         const float rotation = window.Sector * (.5f * random_stream{ points.Cells[Owner].WindowState }.next() + .5f);
         return owner_window(Q, query, Owner, w, window, rotation, {}, Params.AnalyticBoundary);
      }
      const bool cache = w.Norm IS Params.Window.Norm and w.TileBlend IS Params.Window.TileBlend;
      auto vertices = cache ? owner_vertices(key, hash, Owner) : std::span<position>{};
      return owner_window(Q, query, Owner, w, Window, cells.Rotation[Owner], vertices, Params.AnalyticBoundary);
   };
   if (Diagnostic != diagnostic::NONE) {
      const auto owner = query.closest_point(Q);
      if (Diagnostic IS diagnostic::CELL_DISTANCE) Value = cellular(owner);
      else Value = std::min(0.5f + 0.5f * random_stream{ points.Cells[owner].WindowState }.next(),
         std::nextafter(1.f, 0.f));
      return true;
   }

   std::array<candidate, NEIGHBOURS> candidates;
   size_t count = 0;
   const auto mode = Params.Feature.Mixture;
   const bool weighted = mode != mixture::PRIORITY and mode != mixture::NEIGHBOUR_MAX;
   const bool normalise = w.Shape IS window_shape::NORMALISED_EXPONENTIAL;
   auto owner_weight = [&](uint32_t Owner) {
      const float raw = cellular(Owner);
      if (w.Decay != Params.Window.Decay) return w.Blend * prepare_window(w, Window.Footprint).profile(raw, w.Decay);
      return w.Blend * Window.profile(raw, w.Decay);
   };

   if (weighted and w.Blend >= 1) {
      const auto owner = query.closest_point(Q);
      const float window = owner_weight(owner);
      if (mode IS mixture::CONSTANT or window IS 0) {
         Value = normalise and window > 0 ? 1 : window;
         return true;
      }
      candidates[count++] = { owner, window };
   }
   else if (mode IS mixture::NEIGHBOUR_MAX and cells.Count <= NEIGHBOURS) {
      for (uint32_t i = 0; i < cells.Count; ++i) candidates[count++] = { i, 0 };
   }
   else if (weighted and cells.Count <= NEIGHBOURS and w.TileBlend IS 0) {
      // Every cell participates.  Only the owner needs ranking, including when it lies outside the footprint.
      uint32_t owner = 0;
      alignas(16) float distances[(NEIGHBOURS + 3) & ~3];
#ifdef FILTER_SSE2
      if (query.vectorisable()) owner = query.nearest(Q, distances);
      else
#endif
      {
         for (uint32_t i = 0; i < cells.Count; ++i) {
            distances[i] = query.seed_distance(Q, i);
            if (distances[i] < distances[owner]) owner = i;
         }
      }
      for (uint32_t i = 0; i < cells.Count; ++i) {
         float window = i IS owner and w.Blend > 0 ? owner_weight(i) : 0;
         if (distances[i] <= Window.Footprint) window += (1 - w.Blend) * Window.regular(w.Shape, distances[i]);
         if (window > 0) candidates[count++] = { i, window };
      }
   }
   else {
      neighbour_list list;
      const float radius = query.Squared ? Window.Footprint * Window.Footprint : Window.Footprint;
      const bool trim = weighted and w.TileBlend IS 0 and w.Blend IS 0 and w.Shape != window_shape::BOX;
      const auto size = order_neighbours(Q, query, list, trim ? radius : INFINITE_DISTANCE);
      for (size_t i = 0; i < size; ++i) {
         const auto [index, d] = list[i];
         float window = 0;
         if (weighted) {
            if (i IS 0 and w.Blend > 0) window = owner_weight(index);
            const float distance = w.TileBlend > 0 ? query.seed_distance(Q, index) : (query.Squared ? std::sqrt(d) : d);
            window += (1 - w.Blend) * Window.regular(w.Shape, distance);
            if (window IS 0) continue;
         }
         candidates[count++] = { index, window };
      }
   }
   Value = float(slot->Features.sample({ Q.X, Q.Y }, std::span(candidates).first(count), normalise,
      Controls ? &Controls->Feature : nullptr));
   return true;
}

//********************************************************************************************************************
// Allocate only when a cellular window is actually evaluated.  Allocation failure disables this optional cache.

std::span<position> raster_sampler::owner_vertices(pavement_key Key, uint32_t Hash, uint32_t Owner)
{
   if (not SlotCount) return {};
   const size_t sectors = Window.Sectors;
   if (not Vertices) {
      Vertices.reset(new (std::nothrow) position[SlotCount * PointsPerPavement * sectors]);
      Slots.reset(new (std::nothrow) vertex_slot[SlotCount]);
      if (not Vertices or not Slots) {
         Vertices.reset();
         Slots.reset();
         SlotCount = 0;
         return {};
      }
   }

   const size_t index = Hash & (SlotCount - 1);
   auto &slot = Slots[index];
   if (not slot.Used or slot.Key != Key) slot = { Key, {}, true };
   const std::span<position> result{ Vertices.get() + (index * PointsPerPavement + Owner) * sectors, sectors };
   if (not slot.Ready[Owner]) {
      const float empty = std::numeric_limits<float>::quiet_NaN();
      std::ranges::fill(result, position{ empty, empty });
      slot.Ready[Owner] = true;
   }
   return result;
}

} // namespace pptbf
