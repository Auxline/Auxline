// SPDX-License-Identifier: Apache-2.0
#include "audio/audio.h"
#include "codec/codec.h"
static constexpr u32 aacframe= 1024;
static const i16 tree1[160]= {-41, 1,   38,  2,   19,  3,   33,  4,   28,  5,   11,  6,   16,  7,   25,  8,   9,   14,  10,  58,  -1,  -75, 12,  55,  13,  59,  -22,
                              -2,  15,  76,  -19, -3,  23,  17,  18,  46,  -12, -4,  52,  20,  21,  44,  22,  73,  -5,  -29, 24,  78,  -6,  -10, 50,  26,  32,  27,
                              -73, -7,  47,  29,  42,  30,  31,  77,  -8,  -30, -81, -9,  34,  36,  74,  35,  -11, -69, 37,  41,  -13, -67, 39,  60,  40,  71,  -68,
                              -14, -15, -31, 72,  43,  -26, -16, 45,  62,  -17, -45, -18, -72, 48,  63,  49,  75,  -74, -20, 51,  57,  -61, -21, 53,  65,  54,  70,
                              -59, -23, 79,  56,  -24, -80, -25, -57, -63, -27, -28, -54, 69,  61,  -44, -32, -71, -33, 67,  64,  -34, -56, 66,  68,  -35, -43, -48,
                              -36, -77, -37, -42, -38, -39, -47, -40, -50, -66, -46, -65, -49, -53, -51, -62, -52, -55, -79, -60, -58, -76, -64, -70, -78};
static const i16 tree2[160]= {38,  1,   20,  2,   9,   3,   16,  4,   29,  5,   6,   13,  7,   24,  -21, 8,   -57, -1,  46,  10,  57,  11,  61,  12,  -16, -2,  27,
                              14,  15,  79,  -55, -3,  35,  17,  18,  59,  26,  19,  -6,  -4,  21,  32,  22,  64,  37,  23,  -65, -5,  56,  25,  -81, -7,  -8,  -18,
                              45,  28,  -9,  -73, 30,  66,  55,  31,  -10, -52, 42,  33,  34,  76,  -31, -11, 36,  49,  -12, -56, -13, -59, 39,  51,  -41, 40,  -68,
                              41,  -14, -42, 44,  43,  -29, -15, -17, -51, -63, -19, 73,  47,  75,  48,  -20, -34, -74, 50,  -60, -22, 62,  52,  53,  70,  -50, 54,
                              -35, -23, -54, -24, -25, -27, 78,  58,  -72, -26, 60,  74,  -28, -70, -30, -80, 69,  63,  -32, -44, 68,  65,  -69, -33, 67,  77,  -58,
                              -36, -37, -71, -38, -40, 72,  71,  -49, -39, -47, -43, -45, -67, -64, -46, -48, -66, -77, -53, -78, -61, -62, -76, -75, -79};
static const i16 tree3[160]= {-1,  1,   2,   4,   3,   10,  -28, -2,  11,  5,   6,   13,  52,  7,   55,  8,   -38, 9,   -55, -3,  -10, -4,  12,  27,  -37, -5, 14,
                              22,  15,  17,  16,  20,  -6,  -64, 18,  29,  32,  19,  -67, -7,  -49, 21,  -8,  -17, 34,  23,  24,  38,  25,  53,  56,  26,  -9, -18,
                              28,  31,  -13, -11, 33,  30,  -19, -12, -31, -14, -46, -15, -22, -16, 44,  35,  57,  36,  37,  63,  -35, -20, 48,  39,  46,  40, 50,
                              41,  42,  65,  -54, 43,  -21, -61, 67,  45,  -23, -43, 47,  59,  -25, -24, 49,  61,  -26, 70,  51,  68,  -27, -80, -29, -40, 69, 54,
                              -30, -56, -41, -32, -65, -33, -44, 58,  -47, -34, 60,  78,  -36, -74, 62,  64,  -39, -59, -68, -42, -45, -77, 66,  71,  -48, 75, -58,
                              -50, -71, -51, -76, -52, -73, -53, 77,  72,  74,  73,  -57, 76,  -72, -60, -62, -69, -75, -63, -66, 79,  -70, -79, -81, -78};
static const i16 tree4[160]= {1,   4,   32,  2,   54,  3,   -37, -1,  5,   8,   16,  6,   31,  7,   -2,  -11, 14,  9,   17,  10,  11,  24,  22,  12,  55, 13,  -3,
                              21,  15,  62,  -4,  -10, -5,  -31, 34,  18,  56,  19,  30,  20,  -22, -6,  -19, -7,  37,  23,  -30, -8,  48,  25,  38,  26, 45,  27,
                              28,  52,  29,  41,  -9,  -61, -56, -12, -29, -13, 33,  60,  -41, -14, 35,  42,  -17, 36,  -15, -43, -16, -20, 39,  58,  40, 44,  -18,
                              -74, -21, -57, 43,  61,  -23, -33, -24, -62, 75,  46,  79,  47,  -25, -73, 66,  49,  72,  50,  73,  51,  -70, -26, 53,  76, -81, -27,
                              -32, -28, -34, -55, 57,  68,  -35, -64, 59,  69,  -36, -80, -38, -40, -47, -39, 63,  70,  65,  64,  -50, -42, -68, -44, 74, 67,  -71,
                              -45, -58, -46, -48, -60, 78,  71,  -49, -59, -51, -69, -52, -76, -53, -77, -66, -54, -79, 77,  -75, -63, -67, -65, -72, -78};
static const i16 tree5[160]= {-41, 1,   68,  2,   66,  3,   53,  4,   38,  5,   34,  6,   19,  7,   16,  8,   13,  9,   28,  10,  31,  11,  30,  12,  -81, -1, 27,
                              14,  50,  15,  -64, -2,  32,  17,  18,  77,  -3,  -79, 23,  20,  21,  25,  22,  63,  -4,  -45, 24,  79,  -37, -5,  73,  26,  -6, -46,
                              -71, -7,  29,  49,  -8,  -72, -73, -9,  -74, -10, 33,  48,  -65, -11, 51,  35,  36,  46,  37,  62,  -12, -66, 42,  39,  40,  44, 41,
                              64,  -13, -53, 43,  74,  -14, -68, 45,  72,  -15, -67, 78,  47,  -16, -20, -17, -27, -18, -80, -19, -75, 61,  52,  -21, -57, 57, 54,
                              55,  59,  56,  65,  -22, -60, 58,  75,  -23, -43, 60,  71,  -24, -58, -25, -61, -26, -56, -76, -28, -69, -29, -30, -52, 70,  67, -31,
                              -51, 69,  76,  -32, -50, -49, -33, -34, -48, -47, -35, -54, -36, -38, -44, -59, -39, -42, -40, -55, -63, -70, -62, -78, -77};
static const i16 tree6[160]= {60,  1,   47,  2,   32,  3,   28,  4,   15,  5,   12,  6,   22,  7,   77,  8,   11,  9,   21,  10,  -1,  -73, -8,  -2,  13,  19,  14,
                              42,  -7,  -3,  25,  16,  17,  65,  56,  18,  -6,  -4,  20,  55,  -5,  -79, -81, -9,  74,  23,  -45, 24,  -10, -18, 40,  26,  27,  41,
                              -65, -11, 36,  29,  30,  43,  -70, 31,  -12, -26, 45,  33,  38,  34,  35,  57,  -13, -53, 37,  67,  -68, -14, 39,  64,  -15, -69, -16,
                              -71, -17, -46, -63, -19, 76,  44,  -56, -20, 54,  46,  -21, -61, 48,  51,  -31, 49,  75,  50,  -24, -22, 52,  58,  53,  72,  -23, -34,
                              -57, -25, -75, -27, -28, -78, -47, -29, 68,  59,  -30, -43, 69,  61,  62,  63,  -32, -51, -33, -49, -67, -35, 73,  66,  -36, -37, -38,
                              -44, -52, -39, 71,  70,  -40, -42, -41, -50, -59, -48, -54, -76, -77, -55, -58, -60, -62, -66, 78,  79,  -64, -74, -72, -80};
static const i16 tree7[126]= {-1,  1,   2,   3,   -9,  -2,  4,   7,   -10, 5,   28, 6,  -17, -3,  8,   11,  29,  9,   10,  31,  -4,  38,  12,  18,  13,  15,
                              39,  14,  -5,  -33, 16,  34,  40,  17,  -43, -6,  19, 23, 41,  20,  36,  21,  22,  47,  -31, -7,  43,  24,  25,  51,  50,  26,
                              -32, 27,  -57, -8,  -18, -11, 30,  37,  -26, -12, 32, 33, -13, -34, -14, -42, 54,  35,  -15, -36, -51, -16, -19, -25, -20, -27,
                              -28, -21, -35, -22, 46,  42,  -44, -23, 48,  44,  45, 59, -52, -24, -30, -29, -49, -37, 49,  55,  -58, -38, -46, -39, 52,  57,
                              56,  53,  -61, -40, -50, -41, -59, -45, -54, -47, 58, 60, -48, -62, -60, -53, 61,  62,  -63, -55, -56, -64};
static const i16 tree8[126]= {1,   6,   29,  2,   5,   3,   -19, 4,   -1,  -17, -11, -2,  7,   10,  8,   32,  9,   31,  -3,  -26, 11,  17,  12,  14,  13,  50,
                              -4,  -36, 35,  15,  51,  16,  -45, -5,  37,  18,  19,  22,  20,  47,  21,  56,  -53, -6,  40,  23,  24,  26,  57,  25,  -7,  -62,
                              62,  27,  59,  28,  -8,  -64, -10, 30,  -18, -9,  -12, -27, 42,  33,  34,  43,  -13, -35, 44,  36,  -14, -44, 45,  38,  39,  52,
                              -50, -15, 41,  54,  -16, -47, -20, 49,  -21, -25, -42, -22, 55,  46,  -23, -51, 48,  60,  -59, -24, -28, -34, -29, -43, -30, -37,
                              53,  58,  -31, -52, -32, 61,  -38, -33, -39, -58, -49, -40, -46, -41, -48, -57, -54, -60, -55, -61, -63, -56};
static const i16 tree9[336]= {
-1,   1,    2,    3,    -14,  -2,   4,    7,    -15,  5,    53,   6,    -27,  -3,   8,   16,   9,    12,   74,   10,   -17,  11,   -40,  -4,   54,   13,   56,   14,
90,   15,   -5,   -53,  17,   26,   18,   22,   57,   19,   112,  20,   -56,  21,   -6,  -33,  59,   23,   24,   77,   25,   79,   -93,  -7,   27,   34,   28,   65,
63,   29,   30,   32,   31,   91,   -8,   -120, 33,   124,  -47,  -9,   35,   44,   36,  40,   83,   37,   38,   69,   39,   125,  -10,  -146, 71,   41,   94,   42,
43,   138,  -148, -11,  86,   45,   46,   129,  47,   50,   110,  48,   49,   128,  -12, -163, 121,  51,   52,   145,  -13,  -151, -28,  -16,  75,   55,   -18,  -54,
-31,  -19,  76,   58,   -20,  -44,  60,   102,  61,   62,   -66,  -21,  -45,  -22,  64,  114,  -23,  -94,  80,   66,   67,   92,   68,   116,  -24,  -96,  106,  70,
-111, -25,  117,  72,   73,   163,  -38,  -26,  -41,  -29,  -30,  -42,  -67,  -32,  78,  104,  -46,  -34,  -107, -35,  81,   136,  82,   135,  -36,  -71,  119,  84,
-110, 85,   -134, -37,  87,   96,   107,  88,   89,   109,  -39,  -124, -55,  -43,  -48, -59,  105,  93,   -49,  -145, 95,   126,  -50,  -75,  97,   99,   127,  98,
-51,  -76,  100,  139,  141,  101,  -162, -52,  103,  113,  -106, -57,  -58,  -119, -61, -60,  -158, -62,  155,  108,  -63,  -87,  -125, -64,  111,  120,  -137, -65,
-68,  -80,  -69,  -81,  115,  123,  -79,  -70,  -84,  -72,  152,  118,  -73,  -97,  -74, -118, -101, -77,  122,  142,  -138, -78,  -82,  -108, -132, -83,  -122, -85,
-86,  -112, -144, -88,  -89,  -157, 130,  146,  131,  133,  143,  132,  -164, -90,  150, 134,  -104, -91,  -105, -92,  137,  144,  -95,  -133, -98,  -160, 140,  164,
-149, -99,  -113, -100, -102, -126, -139, -103, -121, -109, -114, -127, 147,  156,  148, 153,  149,  151,  -115, -140, -116, -152, -117, -128, -123, -135, 154,  159,
-129, -130, -131, -136, 157,  160,  158,  165,  -141, -153, -142, -166, 167,  161,  162, 166,  -143, -155, -159, -147, -161, -150, -165, -154, -156, -169, -167, -168};
static const i16 tree10[336]= {
6,    1,    2,    19,   3,    15,   4,    13,   59,   5,    -1,   -56, 55,   7,    8,    10,   9,    103,  -2,   -17,  86,   11,   12,   87,   -27,  -3,   102,  14,
-4,   -57,  60,   16,   89,   17,   111,  18,   -80,  -5,   20,   25,  63,   21,   22,   68,   23,   66,   121,  24,   -93,  -6,   26,   31,   27,   71,   124,  28,
135,  29,   105,  30,   -36,  -7,   32,   39,   75,   33,   34,   79,  35,   37,   36,   107,  -8,   -113, 129,  38,   -149, -9,   40,   44,   108,  41,   143,  42,
43,   120,  -158, -10,  82,   45,   46,   51,   47,   49,   48,   162, -11,  -104, 166,  50,   -12,  -155, 154,  52,   159,  53,   54,   167,  -168, -13,  58,   56,
-28,  57,   -29,  -14,  -15,  -16,  -18,  -54,  88,   61,   62,   104, -19,  -67,  64,   91,   65,   122,  -20,  -46,  67,   147,  -106, -21,  94,   69,   70,   114,
-22,  -48,  72,   96,   115,  73,   74,   152,  -23,  -99,  117,  76,  149,  77,   78,   156,  -137, -24,  99,   80,   119,  81,   -25,  -159, 83,   132,  101,  84,
-115, 85,   -128, -26,  -30,  -43,  -31,  -55,  -32,  -68,  112,  90,  -81,  -33,  113,  92,   93,   123,  -47,  -34,  95,   138,  -60,  -35,  127,  97,   98,   106,
-37,  -132, 100,  142,  -148, -38,  -163, -39,  -44,  -40,  -42,  -41, -69,  -45,  -49,  -119, -50,  -124, -136, -51,  130,  109,  164,  110,  -162, -52,  -82,  -53,
-70,  -58,  -59,  137,  -109, -61,  151,  116,  -62,  -133, 141,  118, -63,  -92,  -138, -64,  -65,  -127, -95,  -66,  -71,  -83,  -72,  -107, 125,  126,  -73,  -110,
-74,  139,  148,  128,  -75,  -135, -76,  -114, 157,  131,  -150, -77, 133,  145,  165,  134,  -103, -78,  136,  140,  -120, -79,  -84,  -94,  -85,  -97,  -98,  -86,
-87,  -121, -88,  -105, -102, -89,  144,  161,  -90,  -118, 146,  153, -91,  -140, -108, -96,  -100, -134, -146, 150,  -101, -147, -111, -122, -112, -123, -116, -165,
158,  155,  -157, -117, -145, -125, -126, -160, -129, -142, 163,  160, -130, -156, -139, -131, -144, -141, -166, -143, -161, -151, -152, -164, -153, -154, -167, -169};
static const i16 tree11[576]= {
1,    13,   2,    6,    3,    4,    -1,   -19,  71,   5,    -2,   -36,  72,   7,    8,    10,   9,    76,   -38,  -3,   116,  11,   12,   187,  -52,  -4,   14,   20,   15,
84,   78,   16,   81,   17,   169,  18,   19,   188,  -5,   -51,  21,   31,   22,   26,   23,   89,   175,  24,   202,  25,   -6,   228,  27,   94,   28,   132,  191,  29,
93,   30,   -174, -7,   32,   38,   33,   102,  67,   34,   35,   98,   36,   141,  37,   264,  -8,   -65,  39,   48,   40,   44,   41,   107,  42,   218,  101,  43,   -9,
-229, 164,  45,   236,  46,   221,  47,   -154, -10,  110,  49,   50,   54,   51,   62,   253,  52,   252,  53,   -11,  -217, 55,   58,   56,   279,  269,  57,   -222, -12,
271,  59,   60,   65,   -254, 61,   -15,  -13,  260,  63,   64,   285,  -14,  -251, 284,  66,   -16,  -271, 135,  68,   245,  69,   217,  70,   -17,  -82,  -289, -18,  73,
74,   -20,  -37,  75,   115,  -21,  -53,  -55,  77,   -70,  -22,  79,   119,  118,  80,   -23,  -89,  82,   167,  150,  83,   -24,  -85,  85,   125,  122,  86,   212,  87,
223,  88,   -34,  -25,  90,   129,  91,   155,  92,   226,  -221, -26,  -128, -27,  95,   158,  230,  96,   97,   214,  -191, -28,  204,  99,   274,  100,  -29,  -81,  -30,
-230, 103,  137,  104,  183,  105,  162,  161,  106,  -31,  -207, 146,  108,  109,  186,  -260, -32,  209,  111,  112,  238,  222,  113,  267,  114,  -33,  -183, -54,  -35,
117,  148,  -71,  -39,  -40,  -73,  149,  120,  171,  121,  -41,  -104, 123,  151,  286,  124,  -281, -42,  172,  126,  127,  153,  128,  262,  -43,  -93,  130,  177,  131,
229,  -127, -44,  179,  133,  134,  157,  -45,  -160, 136,  194,  -225, -46,  138,  143,  139,  206,  140,  247,  -196, -47,  273,  142,  -48,  -227, 196,  144,  266,  145,
-49,  -115, 208,  147,  -50,  -261, -72,  -56,  -57,  -90,  -106, -58,  152,  189,  -122, -59,  227,  154,  -60,  -86,  190,  156,  -61,  -142, -62,  -112, 159,  181,  160,
193,  -129, -63,  -189, -64,  163,  195,  -131, -66,  233,  165,  166,  256,  -101, -67,  168,  287,  -68,  -278, 199,  170,  -69,  -75,  -74,  -105, 173,  200,  174,  216,
-76,  -284, 270,  176,  -125, -77,  243,  178,  -78,  -111, 242,  180,  -159, -79,  182,  203,  -80,  -190, 184,  224,  185,  265,  -243, -83,  -165, -84,  -87,  -88,  -91,
-102, -108, -92,  -94,  -238, 198,  192,  -95,  -144, -96,  -172, -273, -97,  -98,  -99,  248,  197,  -180, -100, -103, -158, -107, -279, 241,  201,  -109, -170, -110, -126,
-224, -113, 205,  255,  -147, -114, 207,  232,  -116, -181, -206, -117, 249,  210,  257,  211,  -215, -118, 213,  215,  -119, -283, -120, -177, -123, -121, -124, -285, -130,
-146, 219,  220,  -132, -212, -133, -259, -257, -134, -135, 251,  -282, -136, 275,  225,  -211, -137, -138, -255, -140, -139, -141, -288, -143, -156, 231,  244,  -175, -145,
-258, -148, 235,  234,  -231, -149, -246, -150, 276,  237,  -263, -151, 258,  239,  240,  281,  -200, -152, -153, -274, -173, -155, -157, -272, -176, -161, -193, 246,  -192,
-162, -163, -244, -164, -245, 250,  277,  -167, -166, -168, -264, -216, -169, 278,  254,  -249, -171, -179, -178, -182, -198, -184, -248, 259,  268,  -185, -233, 263,  261,
-186, -235, -187, -286, -188, -219, -194, -223, -195, -242, -197, -240, -199, -202, -232, -201, -203, -252, -287, -204, 283,  272,  -237, -205, -226, -208, -241, -209, -210,
-228, -213, -262, -214, -247, -218, -265, 282,  280,  -269, -220, -250, -234, -236, -268, -239, -253, -270, -256, -266, -267, -280, -275, -276, -277};
static const i16 *const aactrees[11]= {tree1, tree2, tree3, tree4, tree5, tree6, tree7, tree8, tree9, tree10, tree11};
static const i16 aacsftree[240]= {
-61, 1,    92,  2,   90,   3,    87,   4,    83,   5,    79,  6,   74,  7,   72,   8,    67,  9,   62,   10,   56,   11,   52,   12,  44,   13,   14,   22,   18,   15,
16,  98,   17,  106, -1,   105,  42,   19,   21,   20,   -2,  -3,  -20, -4,  29,   23,   24,  35,  27,   25,   26,   33,   -120, -5,  28,   109,  -11,  -6,   110,  30,
113, 31,   32,  34,  -119, -7,   -8,   -16,  -9,   -10,  39,  36,  37,  38,  -12,  -13,  -15, -14, 40,   41,   -17,  -19,  -21,  -18, -24,  43,   -91,  -22,  49,   45,
48,  46,   -89, 47,  -26,  -23,  -29,  -25,  51,   50,   -27, -28, -87, -30, 55,   53,   97,  54,  -31,  -32,  -85,  -33,  60,   57,  58,   59,   -86,  -34,  -37,  -35,
-84, 61,   -38, -36, 66,   63,   65,   64,   -83,  -39,  -82, -40, -81, -41, 70,   68,   71,  69,  -43,  -42,  -46,  -44,  -45,  -80, 73,   94,   -75,  -47,  78,   75,
77,  76,   -74, -48, -73,  -49,  -50,  -72,  82,   80,   -52, 81,  -71, -51, -53,  -70,  86,  84,  -68,  85,   -54,  -69,  -67,  -55, 89,   88,   -56,  -66,  -57,  -65,
-63, 91,   -58, -64, -60,  93,   -62,  -59,  95,   96,   -77, -76, -78, -79, -88,  -90,  99,  102, 100,  101,  -98,  -92,  -93,  -94, 103,  104,  -95,  -96,  -97,  -105,
-99, -100, 107, 108, -101, -102, -103, -118, -104, -121, 116, 111, 119, 112, -111, -106, 114, 115, -107, -108, -109, -110, 117,  118, -112, -113, -114, -115, -116, -117};
static const u16 swb96[42]= {0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  44,  48,  52,  56,  64,  72,  80,  88,  96,  108,
                             120, 132, 144, 156, 172, 188, 212, 240, 276, 320, 384, 448, 512, 576, 640, 704, 768, 832, 896, 960, 1024};
static const u16 swb96s[13]= {0, 4, 8, 12, 16, 20, 24, 32, 40, 48, 64, 92, 128};
static const u16 swb64[48]= {0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  44,  48,  52,  56,  64,  72,  80,  88,  100, 112, 124, 140, 156,
                             172, 192, 216, 240, 268, 304, 344, 384, 424, 464, 504, 544, 584, 624, 664, 704, 744, 784, 824, 864, 904, 944, 984, 1024};
static const u16 swb48[50]= {0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  48,  56,  64,  72,  80,  88,  96,  108, 120, 132, 144, 160, 176, 196,
                             216, 240, 264, 292, 320, 352, 384, 416, 448, 480, 512, 544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 1024};
static const u16 swb48s[15]= {0, 4, 8, 12, 16, 20, 28, 36, 44, 56, 68, 80, 96, 112, 128};
static const u16 swb32[52]= {0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  48,  56,  64,  72,  80,  88,  96,  108, 120, 132, 144, 160, 176, 196, 216,
                             240, 264, 292, 320, 352, 384, 416, 448, 480, 512, 544, 576, 608, 640, 672, 704, 736, 768, 800, 832, 864, 896, 928, 960, 992, 1024};
static const u16 swb24[48]= {0,   4,   8,   12,  16,  20,  24,  28,  32,  36,  40,  44,  52,  60,  68,  76,  84,  92,  100, 108, 116, 124, 136, 148,
                             160, 172, 188, 204, 220, 240, 260, 284, 308, 336, 364, 396, 432, 468, 508, 552, 600, 652, 704, 768, 832, 896, 960, 1024};
static const u16 swb24s[16]= {0, 4, 8, 12, 16, 20, 24, 28, 36, 44, 52, 64, 76, 92, 108, 128};
static const u16 swb16[44]= {0,   8,   16,  24,  32,  40,  48,  56,  64,  72,  80,  88,  100, 112, 124, 136, 148, 160, 172, 184, 196, 212,
                             228, 244, 260, 280, 300, 320, 344, 368, 396, 424, 456, 492, 532, 572, 616, 664, 716, 772, 832, 896, 960, 1024};
static const u16 swb16s[16]= {0, 4, 8, 12, 16, 20, 24, 28, 32, 40, 48, 60, 72, 88, 108, 128};
static const u16 swb8[41]= {0,   12,  24,  36,  48,  60,  72,  84,  96,  108, 120, 132, 144, 156, 172, 188, 204, 220, 236, 252, 268,
                            288, 308, 328, 348, 372, 396, 420, 448, 476, 508, 544, 580, 620, 664, 712, 764, 820, 880, 944, 1024};
static const u16 swb8s[16]= {0, 4, 8, 12, 16, 20, 24, 28, 36, 44, 52, 60, 72, 88, 108, 128};
static const u16 *const swblong[13]= {swb96, swb96, swb64, swb48, swb48, swb32, swb24, swb24, swb16, swb16, swb16, swb8, swb8};
static const u16 *const swbshort[13]= {swb96s, swb96s, swb96s, swb48s, swb48s, swb48s, swb24s, swb24s, swb16s, swb16s, swb16s, swb8s, swb8s};
static const u8 swbslong[13]= {41, 41, 47, 49, 49, 51, 47, 47, 43, 43, 43, 40, 40};
static const u8 swbsshort[13]= {12, 12, 12, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15};
static const u8 tnslong[13]= {31, 31, 34, 40, 42, 51, 46, 46, 42, 42, 42, 39, 39};
static const u8 tnsshort[13]= {9, 9, 10, 14, 14, 14, 14, 14, 14, 14, 14, 14, 14};
enum { single, pair, extra= 4, config, filler, last };
enum { noise= 13, eight= 2, pows= 8192 + 4 * 15 };
static const u32 aacrates[13]= {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
typedef struct prefix {
 i16 next;
 u8 bits, total;
} prefix;
typedef struct fft {
 float window[2][1024], pre[2][512], post[2][512], twiddle[2][512];
 u16 order[512];
} fft;
static struct {
 prefix huffman[12][256];
 float pow43[2 * pows - 1], gain[256];
 i8 unpacked[11][289][4];
 fft fft[2];
} tables;
typedef struct bitpos {
 const u8 *data;
 uz size, at;
} bitpos;
typedef struct shape {
 u32 sequence, window, bands, windows, groups, length[8], all, limit;
 const u16 *edge;
} shape;
typedef struct tns {
 u32 length, order, back;
 float coef[12];
} tns;
typedef struct spikes { u32 count, next, at[4], amp[4]; } spikes;
typedef struct chan {
 shape shape;
 u8 book[8][64];
 i32 scale[8][64];
 float coef[1024];
 u32 filters[8];
 tns tns[8][3];
} chan;
typedef struct past {
 float lapped[1024];
 u32 window;
} past;
static thread_local chan work[2];
typedef struct aacdec {
 u32 rate, channels, seed;
 past past[];
} aacdec;
force u64 peek(const bitpos *b) {
 const uz byte= b->at >> 3, size= b->size >> 3;
 u64 word= 0;
 if(byte + 8 <= size) memcpy(&word, b->data + byte, 8);
 else if(byte < size) memcpy(&word, b->data + byte, size - byte);
 return bswap(word) << (b->at & 7);
}
static u32 take(bitpos *b, u32 n) {
 const u32 value= (u32)(peek(b) >> (64 - n));
 b->at+= n;
 return value;
}
static i32 delta(bitpos *b) {
 const u64 bits= peek(b);
 const prefix p= tables.huffman[0][bits >> 56];
 i32 node= p.next;
 u32 n= p.bits;
 while(node >= 0) node= aacsftree[node * 2 + (i32)((bits << n++) >> 63)];
 b->at+= n;
 return -node - 61;
}
static double bessel(double x) {
 double sum= 1, term= 1;
 for(int k= 1; k < 64 && term >= sum * 1e-17; ++k) {
  term*= (x / (2.0 * k)) * (x / (2.0 * k));
  sum+= term;
 }
 return sum;
}
static void windows(fft *f, u32 size, double alpha) {
 const u32 half= size / 2;
 double kaiser[1025], total= 0, sum= 0;
 for(u32 i= 0; i <= size; ++i) {
  const double ratio= ((double)i - (double)size / 2) / ((double)size / 2);
  total+= kaiser[i]= bessel(mpi * alpha * sqrt(fmax(0, 1 - ratio * ratio)));
 }
 for(u32 i= 0; i < size; ++i) {
  f->window[0][i]= (float)sin(mpi / (2.0 * size) * ((double)i + 0.5));
  f->window[1][i]= (float)sqrt((sum+= kaiser[i]) / total);
 }
 for(u32 i= 0; i < half; ++i) {
  const double a= -mpi * ((double)i + 0.25) / size, b= -mpi * (double)i / size;
  f->pre[0][i]= (float)cos(a);
  f->pre[1][i]= (float)sin(a);
  f->post[0][i]= (float)cos(b);
  f->post[1][i]= (float)sin(b);
  f->order[i]= (u16)(__builtin_bitreverse32(i) >> (clz(half) + 1));
 }
 for(u32 step= 1; step < half; step<<= 1)
  for(u32 i= 0; i < step; ++i) {
   const double angle= -2 * mpi * (double)(i * (half / step / 2)) / half;
   f->twiddle[0][step - 1 + i]= (float)cos(angle);
   f->twiddle[1][step - 1 + i]= (float)sin(angle);
  }
}
static void prefixes(prefix *out, const i16 *tree) {
 for(unsigned i= 0; i < 256; ++i) {
  i16 node= 0;
  u8 bits= 0;
  while(node >= 0 && bits < 8) node= tree[node * 2 + (i32)(i >> (7 - bits++) & 1)];
  out[i]= (prefix){node, bits, bits};
 }
}
static void prepare(void) {
 static const u8 bases[]= {3, 3, 3, 3, 9, 9, 8, 8, 13, 13, 17};
 prefixes(tables.huffman[0], aacsftree);
 for(i32 i= 0; i < 256; ++i) tables.gain[i]= exp2f(0.25f * (float)(i - 100));
 for(uz book= 0; book < countof(bases); ++book) {
  const bool plain= book == 2 || book == 3 || book >= 6;
  const i32 base= bases[book], offset= plain ? 0 : base / 2, count= book < 4 ? 4 : 2;
  prefixes(tables.huffman[book + 1], aactrees[book]);
  for(i32 symbol= 0; symbol < 289; ++symbol)
   for(i32 i= count, rest= symbol; i--; rest/= base) tables.unpacked[book][symbol][i]= (i8)(rest % base - offset);
  for(uz i= 0; i < 256 && plain; ++i) {
   prefix *p= &tables.huffman[book + 1][i];
   for(i32 k= 0; k < count && p->next < 0; ++k) p->total+= tables.unpacked[book][-p->next - 1][k] != 0;
  }
 }
 for(int i= 0; i < pows; ++i) tables.pow43[pows - 1 - i]= -(tables.pow43[pows - 1 + i]= exp2f(1.3333334f * log2f((float)i)));
 windows(&tables.fft[0], 1024, 4);
 windows(&tables.fft[1], 128, 6);
}
static f8 splat(float v) { return (f8){v, v, v, v, v, v, v, v}; }
static f8 mirror(f8 v) { return shuf(v, v, 7, 6, 5, 4, 3, 2, 1, 0); }
static void cross(f8 *re, f8 *im, u32 a, u32 b, f8 wr, f8 wi) {
 const f8 tr= re[b] * wr - im[b] * wi, ti= re[b] * wi + im[b] * wr;
 re[b]= re[a] - tr;
 im[b]= im[a] - ti;
 re[a]+= tr;
 im[a]+= ti;
}
static void scatter(f8 rows[8], float *to, const u16 *order) {
 turn4(rows);
 turn4(rows + 4);
 for(u32 i= 0; i < 4; ++i) {
  store8(to + order[i], shuf(rows[i], rows[i + 4], 0, 1, 2, 3, 8, 9, 10, 11));
  store8(to + order[i + 4], shuf(rows[i], rows[i + 4], 4, 5, 6, 7, 12, 13, 14, 15));
 }
}
static void lapadd(float *out, u32 at, f8 forward, f8 backward, const float *rise, const float *fall, float *lapped) {
 const f8 lanes[2]= {shuf(forward, backward, 0, 15, 1, 14, 2, 13, 3, 12), shuf(forward, backward, 4, 11, 5, 10, 6, 9, 7, 8)};
 for(u32 half= 0; half < 2; ++half, at+= 8)
  if(!lapped) store8(out + at, lanes[half]);
  else if(at < 1024) store8(out + at, lanes[half] * load8(rise + at) + load8(lapped + at));
  else store8(lapped + at - 1024, lanes[half] * mirror(load8(fall + 2040 - at)));
}
static void imdct(const float *in, float *out, u32 n, const float *rise, const float *fall, float *lapped) {
 static const u8 reversed[8]= {0, 4, 2, 6, 1, 5, 3, 7};
 const fft *f= &tables.fft[n != 1024];
 const float *wr= f->twiddle[0], *wi= f->twiddle[1];
 const u32 quarter= n / 2, eighth= quarter / 8;
 alignas(32) float re[512], im[512];
 for(u32 base= 0; base < eighth; base+= 8) {
  f8 a[8], b[8];
  for(u32 row= 0; row < 8; ++row) {
   const u32 i= reversed[row] * eighth + base;
   const f8 x= shuf(load8(in + 2 * i), load8(in + 2 * i + 8), 0, 2, 4, 6, 8, 10, 12, 14);
   const f8 y= shuf(load8(in + n - 16 - 2 * i), load8(in + n - 8 - 2 * i), 15, 13, 11, 9, 7, 5, 3, 1), c= load8(f->pre[0] + i), s= load8(f->pre[1] + i);
   a[row]= x * c - y * s;
   b[row]= x * s + y * c;
  }
  for(u32 step= 1; step < 8; step*= 2)
   for(u32 row= 0; row < 8; ++row)
    if(!(row & step)) cross(a, b, row, row + step, splat(wr[step - 1 + (row & (step - 1))]), splat(wi[step - 1 + (row & (step - 1))]));
  scatter(a, re, f->order + base);
  scatter(b, im, f->order + base);
 }
 u32 half= 8;
 for(; half * 2 < quarter; half*= 4)
  for(u32 start= 0; start < quarter; start+= half * 4)
   for(u32 i= 0; i < half; i+= 8) {
    f8 a[4], b[4];
    float *r= re + start + i, *m= im + start + i;
    for(u32 lane= 0; lane < 4; ++lane) {
     a[lane]= load8(r + lane * half);
     b[lane]= load8(m + lane * half);
    }
    const f8 c= load8(wr + half - 1 + i), s= load8(wi + half - 1 + i);
    cross(a, b, 0, 1, c, s);
    cross(a, b, 2, 3, c, s);
    cross(a, b, 0, 2, load8(wr + 2 * half - 1 + i), load8(wi + 2 * half - 1 + i));
    cross(a, b, 1, 3, load8(wr + 3 * half - 1 + i), load8(wi + 3 * half - 1 + i));
    for(u32 lane= 0; lane < 4; ++lane) {
     store8(r + lane * half, a[lane]);
     store8(m + lane * half, b[lane]);
    }
   }
 for(u32 i= 0; i < quarter - half; i+= 8) {
  f8 a[2]= {load8(re + i), load8(re + i + half)}, b[2]= {load8(im + i), load8(im + i + half)};
  cross(a, b, 0, 1, load8(wr + half - 1 + i), load8(wi + half - 1 + i));
  store8(re + i, a[0]);
  store8(im + i, b[0]);
  store8(re + i + half, a[1]);
  store8(im + i + half, b[1]);
 }
 for(u32 front= 0; front < quarter / 2; front+= 8) {
  const u32 back= quarter - 8 - front;
  const f8 scale= splat(1 / (32768 * (float)n));
  f8 even[2], odd[2];
  for(u32 side= 0; side < 2; ++side) {
   const u32 i= side ? back : front;
   const f8 r= load8(re + i), m= load8(im + i), c= load8(f->post[0] + i), s= load8(f->post[1] + i);
   even[side]= (r * c - m * s) * scale;
   odd[side]= -(r * s + m * c) * scale;
  }
  lapadd(out, 2 * (quarter / 2 - 8 - front), even[1], odd[0], rise, fall, lapped);
  lapadd(out, quarter + 2 * front, -odd[0], -even[1], rise, fall, lapped);
  lapadd(out, quarter + 2 * back, -odd[1], -even[0], rise, fall, lapped);
  lapadd(out, 3 * quarter + 2 * front, -even[0], -odd[1], rise, fall, lapped);
 }
}
static void fltbank(const chan *ch, past *p, float *out) {
 const u32 sequence= ch->shape.sequence;
 const float *before= tables.fft[0].window[p->window], *now= tables.fft[0].window[ch->shape.window];
 const float *brief= tables.fft[1].window[p->window], *next= tables.fft[1].window[ch->shape.window];
 float frame[2048];
 p->window= ch->shape.window;
 if(!sequence) {
  imdct(ch->coef, out, 1024, before, now, p->lapped);
  return;
 }
 if(sequence == eight) {
  float part[256];
  memset(frame, 0, sizeof(frame));
  for(u32 w= 0; w < 8; ++w) {
   const float *left= w ? next : brief;
   float *to= frame + 448 + w * 128;
   imdct(ch->coef + w * 128, part, 128, nullptr, nullptr, nullptr);
   for(u32 i= 0; i < 128; ++i) {
    to[i]+= part[i] * left[i];
    to[128 + i]+= part[128 + i] * next[127 - i];
   }
  }
 } else {
  imdct(ch->coef, frame, 1024, nullptr, nullptr, nullptr);
  if(sequence == 3) {
   memset(frame, 0, 448 * sizeof(float));
   for(u32 i= 0; i < 128; ++i) frame[448 + i]*= brief[i];
   for(u32 i= 0; i < 1024; ++i) frame[1024 + i]*= now[1023 - i];
  } else {
   for(u32 i= 0; i < 1024; ++i) frame[i]*= before[i];
   for(u32 i= 0; i < 128; ++i) frame[1472 + i]*= next[127 - i];
   memset(frame + 1600, 0, 448 * sizeof(float));
  }
 }
 for(u32 i= 0; i < 1024; ++i) {
  out[i]= frame[i] + p->lapped[i];
  p->lapped[i]= frame[1024 + i];
 }
}
static void readshape(bitpos *b, u32 rate, shape *s) {
 take(b, 1);
 *s= (shape){.sequence= take(b, 2), .windows= 1, .groups= 1, .length= {1}};
 s->window= take(b, 1);
 if(s->sequence != eight) {
  s->bands= take(b, 6);
  s->all= swbslong[rate];
  s->edge= swblong[rate];
  s->limit= tnslong[rate];
  take(b, 1);
  return;
 }
 s->bands= take(b, 4);
 for(u32 left= 7, joined= take(b, 7); left--;) {
  s->groups+= !(joined >> left & 1);
  ++s->length[s->groups - 1];
 }
 s->windows= 8;
 s->all= swbsshort[rate];
 s->edge= swbshort[rate];
 s->limit= tnsshort[rate];
}
static void readbooks(bitpos *b, chan *ch) {
 const u32 width= ch->shape.sequence == eight ? 3 : 5, more= (1U << width) - 1;
 for(u32 g= 0; g < ch->shape.groups; ++g)
  for(u32 band= 0; band < ch->shape.bands;) {
   const u32 book= take(b, 4);
   u32 n= 0, part;
   do n+= part= take(b, width);
   while(part == more);
   memset(ch->book[g] + band, (int)book, n);
   band+= n;
  }
}
static void readscl(bitpos *b, chan *ch, i32 gain) {
 i32 hiss= gain - 90, balance= 0;
 bool first= true;
 for(u32 g= 0; g < ch->shape.groups; ++g)
  for(u32 band= 0; band < ch->shape.bands; ++band) {
   const u8 book= ch->book[g][band];
   i32 *scale= &ch->scale[g][band];
   if(!book) *scale= 0;
   else if(book > noise) *scale= balance+= delta(b);
   else if(book < noise) *scale= gain+= delta(b);
   else *scale= hiss+= first ? (i32)take(b, 9) - 256 : delta(b);
   first&= book != noise;
  }
}
static void readtns(bitpos *b, chan *ch) {
 const bool brief= ch->shape.sequence == eight;
 memset(ch->filters, 0, sizeof(ch->filters));
 if(!take(b, 1)) return;
 for(u32 w= 0; w < ch->shape.windows; ++w) {
  ch->filters[w]= take(b, brief ? 1 : 2);
  if(!ch->filters[w]) continue;
  const u32 resbits= take(b, 1) + 3;
  for(tns *t= ch->tns[w]; t < ch->tns[w] + ch->filters[w]; ++t) {
   t->length= take(b, brief ? 4 : 6);
   t->order= take(b, brief ? 3 : 5);
   if(!t->order) continue;
   t->back= take(b, 1);
   const u32 bits= resbits - take(b, 1);
   double lpc[countof(t->coef)], old[countof(t->coef)];
   for(u32 i= 0; i < t->order; ++i) {
    const u32 raw= take(b, bits);
    const i32 value= raw >> (bits - 1) ? (i32)raw - (1 << bits) : (i32)raw;
    const double k= sin((double)value / (((double)(1 << (resbits - 1)) - (value < 0 ? -0.5 : 0.5)) / (mpi / 2)));
    memcpy(old, lpc, i * sizeof(*lpc));
    for(u32 j= 0; j < i; ++j) lpc[j]= old[j] + k * old[i - 1 - j];
    lpc[i]= k;
   }
   for(u32 i= 0; i < t->order; ++i) t->coef[i]= (float)lpc[i];
  }
 }
}
force void readband(bitpos *b, float *to, u32 first, u32 width, float gain, u8 book, spikes *s, u32 count, bool plain) {
 const i16 *tree= aactrees[book - 1];
 const prefix *starts= tables.huffman[book];
 const i8(*unpacked)[4]= tables.unpacked[book - 1];
 const bool runs= tree[0] < 0 && !s->count;
 u64 bits= peek(b);
 u32 used= 0;
 for(u32 i= 0; i < width; i+= count) {
  if(used > 32) {
   b->at+= used;
   bits= peek(b);
   used= 0;
  }
  const u32 run= runs ? (u32)__builtin_clzll(bits | 1ULL << 39) : 0;
  if(run > 3) {
   const u32 skipped= run < (width - i) / count ? run : (width - i) / count;
   i+= (skipped - 1) * count;
   bits<<= skipped;
   used+= skipped;
   continue;
  }
  const prefix p= starts[bits >> 56];
  i32 node= p.next, values[4];
  u32 sign= p.bits, total= p.total;
  if(node >= 0) {
   while(node >= 0) node= tree[node * 2 + (i32)((bits << sign++) >> 63)];
   total= sign;
   for(u32 k= 0; k < count && plain; ++k) total+= unpacked[-node - 1][k] != 0;
  }
  for(u32 k= 0; k < count; ++k) {
   values[k]= unpacked[-node - 1][k];
   if(!plain) continue;
   const u32 some= values[k] != 0;
   const i32 flip= -(i32)((u32)((bits << sign) >> 63) & some);
   values[k]= (values[k] ^ flip) - flip;
   sign+= some;
  }
  bits<<= total;
  used+= total;
  if(book == 11 && (abs(values[0]) == 16 || abs(values[1]) == 16)) {
   b->at+= used;
   for(u32 k= 0; k < count; ++k) {
    if(abs(values[k]) != 16) continue;
    const u64 escape= peek(b);
    const u32 ones= (u32)__builtin_clzll(~escape | 1);
    const i32 value= (i32)((16U << ones) + (u32)((escape << (ones + 1)) >> (60 - ones)));
    values[k]= values[k] < 0 ? -value : value;
    b->at+= 2 * ones + 5;
   }
   bits= peek(b);
   used= 0;
  }
  for(u32 k= 0; s->count && k < count; ++k)
   for(; s->next < s->count && s->at[s->next] <= first + i + k; ++s->next)
    if(s->at[s->next] == first + i + k) values[k]+= values[k] > 0 ? (i32)s->amp[s->next] : -(i32)s->amp[s->next];
  for(u32 k= 0; k < count; ++k) to[i + k]= tables.pow43[pows - 1 + values[k]] * gain;
 }
 b->at+= used;
}
static void readcoefs(bitpos *b, chan *ch, spikes *s) {
 memset(ch->coef, 0, sizeof(ch->coef));
 for(u32 g= 0, start= 0; g < ch->shape.groups; start+= ch->shape.length[g++])
  for(u32 band= 0; band < ch->shape.bands; ++band) {
   const u8 book= ch->book[g][band];
   if(!book || book >= noise) continue;
   const u32 first= ch->shape.edge[band], width= ch->shape.edge[band + 1] - first;
   const float gain= tables.gain[ch->scale[g][band]];
   for(u32 w= start; w < start + ch->shape.length[g]; ++w) {
    float *to= ch->coef + w * 128 + first;
    if(book <= 2) readband(b, to, first, width, gain, book, s, 4, false);
    else if(book <= 4) readband(b, to, first, width, gain, book, s, 4, true);
    else if(book <= 6) readband(b, to, first, width, gain, book, s, 2, false);
    else if(book <= 10) readband(b, to, first, width, gain, book, s, 2, true);
    else readband(b, to, first, width, gain, 11, s, 2, true);
   }
  }
}
static void addnoise(aacdec *d, chan *ch) {
 for(u32 g= 0, start= 0; g < ch->shape.groups; start+= ch->shape.length[g++])
  for(u32 band= 0; band < ch->shape.bands; ++band)
   for(u32 w= start; ch->book[g][band] == noise && w < start + ch->shape.length[g]; ++w) {
    const u32 first= ch->shape.edge[band], end= ch->shape.edge[band + 1];
    float *coef= ch->coef + w * 128, energy= 0;
    for(u32 i= first; i < end; ++i) {
     d->seed= d->seed * 1'664'525 + 1'013'904'223;
     coef[i]= (float)(i32)d->seed;
     energy+= coef[i] * coef[i];
    }
    const float gain= exp2f(0.25f * (float)ch->scale[g][band]) / sqrtf(energy);
    for(u32 i= first; i < end; ++i) coef[i]*= gain;
   }
}
static void readchan(aacdec *d, bitpos *b, chan *ch, bool shaped) {
 const i32 gain= (i32)take(b, 8);
 spikes s= {};
 if(!shaped) readshape(b, d->rate, &ch->shape);
 readbooks(b, ch);
 readscl(b, ch, gain);
 if(take(b, 1)) {
  s.count= take(b, 2) + 1;
  const u32 band= take(b, 6);
  for(u32 i= 0, at= ch->shape.edge[band]; i < s.count; ++i) {
   s.at[i]= at+= take(b, 5);
   s.amp[i]= take(b, 4);
  }
 }
 readtns(b, ch);
 take(b, 1);
 readcoefs(b, ch, &s);
}
static void unmix(chan *left, chan *right, u32 mode, const u64 mid[8]) {
 const shape *s= &right->shape;
 for(u32 g= 0, start= 0; g < s->groups; start+= s->length[g++])
  for(u32 band= 0; band < s->bands; ++band) {
   const u8 a= left->book[g][band], b= right->book[g][band];
   const bool used= mid[g] << band >> 63, balance= b > noise, copy= balance || (used && a == noise && b == noise);
   if(!copy && (!used || a >= noise || b >= noise)) continue;
   float scale= copy ? exp2f(0.25f * (float)(balance ? -right->scale[g][band] : right->scale[g][band] - left->scale[g][band])) : 0;
   if(balance && (b == 14) != (mode == 1 && used)) scale= -scale;
   for(u32 w= start; w < start + s->length[g]; ++w)
    for(u32 i= w * 128 + s->edge[band]; i < w * 128 + s->edge[band + 1]; i+= 4) {
     f4 x, y;
     memcpy(&x, left->coef + i, sizeof(x));
     memcpy(&y, right->coef + i, sizeof(y));
     const f4 sum= x + y, out= copy ? x * scale : x - y;
     if(!copy) memcpy(left->coef + i, &sum, sizeof(sum));
     memcpy(right->coef + i, &out, sizeof(out));
    }
  }
}
static void readpair(aacdec *d, bitpos *b, chan *left, chan *right) {
 const bool shared= take(b, 1);
 u32 mode= 0;
 u64 mid[8]= {};
 if(shared) {
  readshape(b, d->rate, &left->shape);
  right->shape= left->shape;
  mode= take(b, 2);
  for(u32 g= 0; mode && g < left->shape.groups; ++g) {
   mid[g]= mode == 2 ? u64max : peek(b);
   if(mode == 1) b->at+= left->shape.bands;
  }
 }
 readchan(d, b, left, shared);
 readchan(d, b, right, shared);
 addnoise(d, left);
 addnoise(d, right);
 if(shared) unmix(left, right, mode, mid);
}
static void filter(chan *ch) {
 const shape *s= &ch->shape;
 const u32 limit= s->limit < s->bands ? s->limit : s->bands;
 for(u32 w= 0; w < s->windows; ++w) {
  u32 top= s->all;
  for(const tns *t= ch->tns[w]; t < ch->tns[w] + ch->filters[w]; ++t) {
   const u32 low= top > t->length ? top - t->length : 0, from= s->edge[low < limit ? low : limit], to= s->edge[top < limit ? top : limit];
   const i32 step= t->back ? -1 : 1;
   float *at= ch->coef + w * 128 + (t->back ? to - 1 : from);
   top= low;
   for(i32 i= 0; i < (i32)(to - from); ++i, at+= step)
    for(i32 k= 1; k <= (i < (i32)t->order ? i : (i32)t->order); ++k) *at-= t->coef[k - 1] * at[-k * step];
  }
 }
}
static aacdec *aacnew(u32 rateindex, u32 channels) {
 static onceflag once= {};
 doonce(&once, prepare);
 aacdec *d= calloc(1, sizeof(*d) + channels * sizeof(*d->past));
 *d= (aacdec){.rate= rateindex, .channels= channels, .seed= 0x1f2e3d4c};
 return d;
}
static void skipconf(bitpos *b) {
 take(b, 10);
 const u32 front= take(b, 4), side= take(b, 4), back= take(b, 4), low= take(b, 2), data= take(b, 3), coupled= take(b, 4);
 for(u32 i= 0; i < 3; ++i)
  if(take(b, 1)) take(b, i == 2 ? 3 : 4);
 b->at+= (front + side + back + coupled) * 5 + (low + data) * 4;
 b->at= (b->at + 7) & ~(uz)7;
 const u32 text= take(b, 8);
 b->at+= text * 8;
}
static void aacdecode(aacdec *d, const u8 *data, uz size, float *pcm) {
 bitpos b= {.data= data, .size= size * 8};
 for(u32 id; b.at < b.size && (id= take(&b, 3)) != last;) {
  if(id <= pair) {
   take(&b, 4);
   if(id == pair) readpair(d, &b, work, work + 1);
   else {
    readchan(d, &b, work, false);
    addnoise(d, work);
   }
  } else if(id == extra) {
   take(&b, 4);
   const bool align= take(&b, 1);
   u32 count= take(&b, 8);
   if(count == 255) count+= take(&b, 8);
   if(align) b.at= (b.at + 7) & ~(uz)7;
   b.at+= count * 8;
  } else if(id == config) {
   skipconf(&b);
  } else if(id == filler) {
   u32 count= take(&b, 4);
   if(count == 15) count+= take(&b, 8) - 1;
   b.at+= count * 8;
  }
 }
 float frame[2][1024];
 for(u32 ch= 0; ch < d->channels; ++ch) {
  filter(&work[ch]);
  fltbank(&work[ch], &d->past[ch], frame[ch]);
 }
 if(d->channels == 1) memcpy(pcm, frame[0], sizeof(frame[0]));
 else
  for(u32 i= 0; i < aacframe; ++i) {
   pcm[2 * i]= frame[0][i];
   pcm[2 * i + 1]= frame[1][i];
  }
}
typedef struct unit { u64 offset : 40, size : 24; } unit;
typedef struct aac {
 pcmfeed pcm;
 mediain *io;
 mstatus fail;
 u32 rateindex, channels;
 u64 lead, frame, *ends, *offsets;
 uz count, loaded, unitcount, unitcap, size, cap;
 unit *units;
 const u8 *data;
 u8 *buf;
 aacdec *decoder;
} aac;
static bool fail(aac *a, mstatus why) {
 if(a->fail == mediaok) a->fail= why;
 return false;
}
static const u8 *glance(aac *a, u64 at, uz n) {
 if(a->data) {
  if(at <= a->size && n <= a->size - at) return a->data + at;
  fail(a, badmedia);
  return nullptr;
 }
 if(n > a->cap) a->buf= growarray(a->buf, &a->cap, n, 1024, 1);
 mstatus status= ioseek(a->io, at);
 if(status == mediaok) status= ioexact(a->io, a->buf, n);
 if(status == mediaok) return a->buf;
 fail(a, status);
 return nullptr;
}
static strview cut(strview s, uz n) { return n < s.size ? (strview){s.data + n, s.size - n} : (strview){}; }
static u32 word(strview s, uz at) { return at + 4 <= s.size ? readbe32((const u8 *)s.data + at) : 0; }
static strview box(strview in, const char *type) {
 while(in.size >= 8) {
  const u32 size= word(in, 0);
  if(size < 8 || size > in.size) break;
  if(!memcmp(in.data + 4, type, 4)) return (strview){in.data + 8, size - 8};
  in= cut(in, size);
 }
 return (strview){};
}
static strview tagged(strview s, char tag) {
 uz size= 0;
 if(!s.size || *s.data != tag) return (strview){};
 do {
  s= cut(s, 1);
  size= size << 7 | (*s.data & 127);
 } while(*s.data & 128);
 s= cut(s, 1);
 return (strview){s.data, size < s.size ? size : s.size};
}
static bool find(aac *a, u64 *at, u64 end, const char *type, u32 *size) {
 while(*at + 8 <= end) {
  const u8 *head= glance(a, *at, 8);
  if(!head) return false;
  const u32 whole= readbe32(head);
  if(whole < 8 || whole > end - *at) break;
  const bool hit= !memcmp(head + 4, type, 4);
  *size= whole - 8;
  *at+= hit ? 8 : whole;
  if(hit) return true;
 }
 return fail(a, nosource);
}
static void push(aac *a, u64 offset, u32 size) {
 if(a->unitcount == a->unitcap) a->units= growarray(a->units, &a->unitcap, a->unitcount + 1, 256, sizeof(*a->units));
 a->units[a->unitcount++]= (unit){offset, size};
}
static bool openmoov(aac *a, u64 *at, u64 end) {
 u32 size;
 const u8 *body= find(a, at, end, "moov", &size) ? glance(a, *at, size) : nullptr;
 if(!body) return false;
 const strview trak= box((strview){(const char *)body, size}, "trak"), stbl= box(box(box(trak, "mdia"), "minf"), "stbl"), elst= box(box(trak, "edts"), "elst");
 const strview esds= box(cut(box(cut(box(stbl, "stsd"), 8), "mp4a"), 28), "esds"), config= tagged(cut(tagged(cut(tagged(cut(esds, 4), 3), 3), 4), 13), 5);
 const unsigned bits= config.size >= 2 ? readbe16((const u8 *)config.data) : 0;
 if(elst.size >= 20) a->lead= *elst.data ? word(elst, 20) : word(elst, 12);
 a->rateindex= bits >> 7 & 15;
 a->channels= bits >> 3 & 15;
 *at+= size;
 return (bits >> 11 == 2 && !(bits & 7) && a->rateindex < countof(aacrates) && a->channels && a->channels <= 2) || fail(a, nosource);
}
static void reserve(aac *a, uz count) {
 a->count= count;
 a->loaded= uzmax;
 a->ends= malloc((2 * count + 1) * sizeof(*a->ends));
 a->offsets= a->ends + count;
}
static void opendash(aac *a, u64 end) {
 u64 at= 0;
 u32 size;
 const u8 *body= openmoov(a, &at, end) && find(a, &at, end, "sidx", &size) ? glance(a, at, size) : nullptr;
 if(!body) return;
 strview s= {(const char *)body, size};
 const u32 gap= *body ? word(s, 24) : word(s, 16), count= word(s, *body ? 28 : 20) & 0xffff;
 reserve(a, count);
 s= cut(s, *body ? 32 : 24);
 *a->offsets= at + size + gap;
 for(uz i= 0; i < count; ++i, s= cut(s, 12)) {
  a->ends[i]= (i ? a->ends[i - 1] : a->lead) + word(s, 4);
  a->offsets[i + 1]= a->offsets[i] + word(s, 0);
 }
}
static void openhls(aac *a) {
 const u64 *ends;
 u64 at= 0;
 uz count;
 a->fail= a->io->ops->segments(a->io, &ends, &count);
 if(a->fail == mediaok) a->fail= a->io->ops->segment(a->io, uzmax, &a->data, &a->size);
 if(a->fail != mediaok || !openmoov(a, &at, a->size)) return;
 reserve(a, count);
 for(uz i= 0; i < count; ++i) {
  const u64 samples= (ends[i] * aacrates[a->rateindex] + 500'000) / 1'000'000;
  a->ends[i]= i + 1 < count ? (samples + aacframe / 2) / aacframe * aacframe : samples;
 }
}
static bool load(aac *a, uz segment) {
 u64 at= 0;
 u32 size;
 a->loaded= uzmax;
 a->unitcount= 0;
 if(a->io->ops->segments) {
  a->data= nullptr;
  a->fail= a->io->ops->segment(a->io, segment, &a->data, &a->size);
  if(a->fail != mediaok) return false;
 } else {
  at= a->offsets[segment];
 }
 do {
  const u8 *body= find(a, &at, a->size, "moof", &size) ? glance(a, at, size) : nullptr;
  if(!body) return false;
  const strview trun= box(box((strview){(const char *)body, size}, "traf"), "trun");
  const u32 flags= word(trun, 0), count= word(trun, 4), stride= 4U * (u32)__builtin_popcount(flags & 0xf00);
  strview rows= cut(trun, 8U + (flags & 1 ? 4 : 0) + (flags & 4 ? 4 : 0));
  uz first= a->unitcount;
  u64 offset= 0;
  for(u32 i= 0; i < count && rows.size >= stride; ++i, rows= cut(rows, stride)) {
   const u32 bytes= word(rows, flags & 0x100 ? 4 : 0);
   push(a, offset, bytes);
   offset+= bytes;
  }
  at+= size;
  if(!find(a, &at, a->size, "mdat", &size)) return false;
  for(; first < a->unitcount; ++first) a->units[first].offset+= at;
  at+= size;
 } while(a->data && box((strview){(const char *)a->data + at, a->size - at}, "moof").size);
 a->loaded= segment;
 return true;
}
static mstatus aacmore(void *state, float *out, i64 *at, uz *frames) {
 aac *a= state;
 const u64 sample= a->frame * aacframe;
 uz k= a->loaded < a->count && a->loaded && sample >= a->ends[a->loaded - 1] ? a->loaded : 0;
 while(k < a->count && sample >= a->ends[k]) ++k;
 const bool live= a->pcm.length == i64max;
 if(k == a->count && (!live || !load(a, k= 1))) return live ? a->fail : mediaeof;
 if(live && sample >= a->ends[1]) a->ends[1]= (a->ends[0]= sample) + a->unitcount * aacframe;
 if(k != a->loaded && !load(a, k)) return a->fail;
 const uz i= (sample - (k ? a->ends[k - 1] : 0)) / aacframe;
 if(i >= a->unitcount) return badmedia;
 const u8 *payload= glance(a, a->units[i].offset, a->units[i].size);
 if(!payload) return a->fail;
 if(!a->decoder) a->decoder= aacnew(a->rateindex, a->channels);
 aacdecode(a->decoder, payload, a->units[i].size, out);
 if(a->io->ops->segments && k + !live < a->count && a->ends[k] - sample <= 3UL * a->pcm.rate) a->io->ops->prefetch(a->io, k + !live);
 *at= (i64)(a->frame++ * aacframe) - (i64)a->lead;
 *frames= aacframe;
 return mediaok;
}
static mstatus aacjump(void *state, u64 sample) {
 aac *a= state;
 const u64 frame= (a->lead + sample) / aacframe;
 a->frame= frame > 4 ? frame - 4 : 0;
 a->fail= mediaok;
 free(a->decoder);
 a->decoder= nullptr;
 return mediaok;
}
static mstatus aacopen(void *state, const demuxin *source, mediainfo *info) {
 aac *a= state;
 a->io= source->io;
 a->size= source->size;
 if(a->io->ops->segments) openhls(a);
 else opendash(a, source->size);
 if(a->fail != mediaok) return a->fail;
 a->pcm= (pcmfeed){.rate= aacrates[a->rateindex], .channels= a->channels, .most= (uz)aacframe * a->channels, .jump= aacjump, .more= aacmore};
 return a->ends[a->count - 1] ? pcmopen(&a->pcm, a->ends[a->count - 1] - a->lead, info) : pcmlive(&a->pcm, info);
}
static void aacclose(void *state) {
 aac *a= state;
 free(a->pcm.cache);
 free(a->decoder);
 free(a->ends);
 free(a->units);
 free(a->buf);
}
const demuxops aacops= {sizeof(aac), aacopen, aacclose, pcmseek, pcmnext};
