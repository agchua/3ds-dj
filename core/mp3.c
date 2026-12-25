// MPEG audio Layer III decoder (ISO 11172-3, 13818-3 and the 2.5 extension), single precision.
// The tables are the numbers of the standard; everything else is written from its formulas:
//   header, side info, bit reservoir -> scale factors -> Huffman + requantize -> stereo -> reorder -> alias -> IMDCT -> polyphase.
// Double is used only while mp3_init builds the tables. Free format is refused.
// A frame whose reservoir data is missing (after a seek) or whose side info is broken still returns its full length: the sound fades to silence.
// The same happens where the stream is provably cut (refused header in between, main data overlapping the frame before, big values running past their end): old reservoir bytes would be decoded as full-scale noise.
// A Xing/Info frame is not special: it decodes to one silent frame. Tables are static, so the first mp3_init must finish before a second thread starts.
#include "dj.h"

#define HUFF_POOL 8064       // u16 entries; tests/test_mp3.c checks the number really used
#define RES_KEEP 511          // most bytes main_data_begin can reach back
#define RES_SIZE (RES_KEEP + 1441 + 64) // + largest frame + zeros for reads past the end

// ------------------------------------------------------------------ numbers from the standard
static const u8 L1[] = {1,3,2,3}, L2[] = {1,3,6,3,3,5,5,5,6}, L3[] = {2,2,6,3,2,5,5,5,6}, L5[] = {1,3,6,7,3,3,6,7,6,6,7,8,7,6,7,8}, L6[] = {3,3,5,7,3,2,4,5,4,4,5,6,6,5,6,7};
static const u8 L7[] = {1,3,6,8,8,9, 3,4,6,7,7,8, 6,5,7,8,8,9, 7,7,8,9,9,9, 7,7,8,9,9,10, 8,8,9,10,10,10};
static const u8 L8[] = {2,3,6,8,8,9, 3,2,4,8,8,8, 6,4,6,8,8,9, 8,8,8,9,9,10, 8,7,8,9,10,10, 9,8,9,9,11,11};
static const u8 L9[] = {3,3,5,6,8,9, 3,3,4,5,6,8, 4,4,5,6,7,8, 6,5,6,7,7,8, 7,6,7,7,8,9, 8,7,8,8,9,9};
static const u8 L10[] = {1,3,6,8,9,9,9,10, 3,4,6,7,8,9,8,8, 6,6,7,8,9,10,9,9, 7,7,8,9,10,10,9,10, 8,8,9,10,10,10,10,10, 9,9,10,10,11,11,10,11, 8,8,9,10,10,10,11,11, 9,8,9,10,10,11,11,11};
static const u8 L11[] = {2,3,5,7,8,9,8,9, 3,3,4,6,8,8,7,8, 5,5,6,7,8,9,8,8, 7,6,7,9,8,10,8,9, 8,8,8,9,9,10,9,10, 8,8,9,10,10,11,10,11, 8,7,7,8,9,10,10,10, 8,7,8,9,10,10,10,10};
static const u8 L12[] = {4,3,5,7,8,9,9,9, 3,3,4,5,7,7,8,8, 5,4,5,6,7,8,7,8, 6,5,6,6,7,8,8,8, 7,6,7,7,8,8,8,9, 8,7,8,8,8,9,8,9, 8,7,7,8,8,9,9,10, 9,8,8,9,9,9,9,10};
static const u8 L13[] = {
  1,4,6,7,8,9,9,10,9,10,11,11,12,12,13,13, 3,4,6,7,8,8,9,9,9,9,10,10,11,12,12,12, 6,6,7,8,9,9,10,10,9,10,10,11,11,12,13,13, 7,7,8,9,9,10,10,10,10,11,11,11,11,12,13,13,
  8,7,9,9,10,10,11,11,10,11,11,12,12,13,13,14, 9,8,9,10,10,10,11,11,11,11,12,11,13,13,14,14, 9,9,10,10,11,11,11,11,11,12,12,12,13,13,14,14, 10,9,10,11,11,11,12,12,12,12,13,13,13,14,16,16,
  9,8,9,10,10,11,11,12,12,12,12,13,13,14,15,15, 10,9,10,10,11,11,11,13,12,13,13,14,14,14,16,15, 10,10,10,11,11,12,12,13,12,13,14,13,14,15,16,17, 11,10,10,11,12,12,12,12,13,13,13,14,15,15,15,16,
  11,11,11,12,12,13,12,13,14,14,15,15,15,16,16,16, 12,11,12,13,13,13,14,14,14,14,14,15,16,15,16,16, 13,12,12,13,13,13,15,14,14,17,15,15,15,17,16,16, 12,12,13,14,14,14,15,14,15,15,16,16,19,18,19,16};
static const u8 L15[] = {
  3,4,5,7,7,8,9,9,9,10,10,11,11,11,12,13, 4,3,5,6,7,7,8,8,8,9,9,10,10,10,11,11, 5,5,5,6,7,7,8,8,8,9,9,10,10,11,11,11, 6,6,6,7,7,8,8,9,9,9,10,10,10,11,11,11,
  7,6,7,7,8,8,9,9,9,9,10,10,10,11,11,11, 8,7,7,8,8,8,9,9,9,9,10,10,11,11,11,12, 9,7,8,8,8,9,9,9,9,10,10,10,11,11,12,12, 9,8,8,9,9,9,9,10,10,10,10,10,11,11,11,12,
  9,8,8,9,9,9,9,10,10,10,10,11,11,12,12,12, 9,8,9,9,9,9,10,10,10,11,11,11,11,12,12,12, 10,9,9,9,10,10,10,10,10,11,11,11,11,12,13,12, 10,9,9,9,10,10,10,10,11,11,11,11,12,12,12,13,
  11,10,9,10,10,10,11,11,11,11,11,11,12,12,13,13, 11,10,10,10,10,11,11,11,11,12,12,12,12,12,13,13, 12,11,11,11,11,11,11,11,12,12,12,12,13,13,12,13, 12,11,11,11,11,11,11,12,12,12,12,12,13,13,13,13};
static const u8 L16[] = {
  1,4,6,8,9,9,10,10,11,11,11,12,12,12,13,9, 3,4,6,7,8,9,9,9,10,10,10,11,12,11,12,8, 6,6,7,8,9,9,10,10,11,10,11,11,11,12,12,9, 8,7,8,9,9,10,10,10,11,11,12,12,12,13,13,10,
  9,8,9,9,10,10,11,11,11,12,12,12,13,13,13,9, 9,8,9,9,10,11,11,12,11,12,12,13,13,13,14,10, 10,9,9,10,11,11,11,11,12,12,12,12,13,13,14,10, 10,9,10,10,11,11,11,12,12,13,13,13,13,15,15,10,
  10,10,10,11,11,11,12,12,13,13,13,13,14,14,14,10, 11,10,10,11,11,12,12,13,13,13,13,14,13,14,13,11, 11,11,10,11,12,12,12,12,13,14,14,14,15,15,14,10, 12,11,11,11,12,12,13,14,14,14,14,14,14,13,14,11,
  12,12,12,12,12,13,13,13,13,15,14,14,14,14,16,11, 14,12,12,12,13,13,14,14,14,16,15,15,15,17,15,11, 13,13,11,12,14,14,13,14,14,15,16,15,17,15,14,11, 9,8,8,9,9,10,10,10,11,11,11,11,11,11,11,8};
static const u8 L24[] = {
  4,4,6,7,8,9,9,10,10,11,11,11,11,11,12,9, 4,4,5,6,7,8,8,9,9,9,10,10,10,10,10,8, 6,5,6,7,7,8,8,9,9,9,9,10,10,10,11,7, 7,6,7,7,8,8,8,9,9,9,9,10,10,10,10,7,
  8,7,7,8,8,8,8,9,9,9,10,10,10,10,11,7, 9,7,8,8,8,8,9,9,9,9,10,10,10,10,10,7, 9,8,8,8,8,9,9,9,9,10,10,10,10,10,11,7, 10,8,8,8,9,9,9,9,10,10,10,10,10,11,11,8,
  10,9,9,9,9,9,9,9,9,10,10,10,10,11,11,8, 10,9,9,9,9,9,9,10,10,10,10,10,11,11,11,8, 11,9,9,9,9,10,10,10,10,10,10,11,11,11,11,8, 11,10,9,9,9,10,10,10,10,10,10,11,11,11,11,8,
  11,10,10,10,10,10,10,10,10,10,11,11,11,11,11,8, 11,10,10,10,10,10,10,10,11,11,11,11,11,11,11,8, 12,10,10,10,10,10,10,11,11,11,11,11,11,11,11,8, 8,7,7,7,7,7,7,7,7,7,7,8,8,8,8,4};
static const u16 H1[] = {1,1,1,0}, H2[] = {1,2,1,3,1,1,3,2,0}, H3[] = {3,2,1,1,1,1,3,2,0}, H5[] = {1,2,6,5,3,1,4,4,7,5,7,1,6,1,1,0}, H6[] = {7,3,5,1,6,2,3,2,5,4,4,1,3,3,2,0};
static const u16 H7[] = {1,2,10,19,16,10, 3,3,7,10,5,3, 11,4,13,17,8,4, 12,11,18,15,11,2, 7,6,9,14,3,1, 6,4,5,3,2,0};
static const u16 H8[] = {3,4,6,18,12,5, 5,1,2,16,9,3, 7,3,5,14,7,3, 19,17,15,13,10,4, 13,5,8,11,5,1, 12,4,4,1,1,0};
static const u16 H9[] = {7,5,9,14,15,7, 6,4,5,5,6,7, 7,6,8,8,8,5, 15,6,9,10,5,1, 11,7,9,6,4,1, 14,4,6,2,6,0};
static const u16 H10[] = {1,2,10,23,35,30,12,17, 3,3,8,12,18,21,12,7, 11,9,15,21,32,40,19,6, 14,13,22,34,46,23,18,7, 20,19,33,47,27,22,9,3, 31,22,41,26,21,20,5,3, 14,13,10,11,16,6,5,1, 9,8,7,8,4,4,2,0};
static const u16 H11[] = {3,4,10,24,34,33,21,15, 5,3,4,10,32,17,11,10, 11,7,13,18,30,31,20,5, 25,11,19,59,27,18,12,5, 35,33,31,58,30,16,7,5, 28,26,32,19,17,15,8,14, 14,12,9,13,14,9,4,1, 11,4,6,6,6,3,2,0};
static const u16 H12[] = {9,6,16,33,41,39,38,26, 7,5,6,9,23,16,26,11, 17,7,11,14,21,30,10,7, 17,10,15,12,18,28,14,5, 32,13,22,19,18,16,9,5, 40,17,31,29,17,13,4,2, 27,12,11,15,10,7,4,1, 27,12,8,12,6,3,1,0};
static const u16 H13[] = {
  1,5,14,21,34,51,46,71,42,52,68,52,67,44,43,19, 3,4,12,19,31,26,44,33,31,24,32,24,31,35,22,14, 15,13,23,36,59,49,77,65,29,40,30,40,27,33,42,16, 22,20,37,61,56,79,73,64,43,76,56,37,26,31,25,14,
  35,16,60,57,97,75,114,91,54,73,55,41,48,53,23,24, 58,27,50,96,76,70,93,84,77,58,79,29,74,49,41,17, 47,45,78,74,115,94,90,79,69,83,71,50,59,38,36,15, 72,34,56,95,92,85,91,90,86,73,77,65,51,44,43,42,
  43,20,30,44,55,78,72,87,78,61,46,54,37,30,20,16, 53,25,41,37,44,59,54,81,66,76,57,54,37,18,39,11, 35,33,31,57,42,82,72,80,47,58,55,21,22,26,38,22, 53,25,23,38,70,60,51,36,55,26,34,23,27,14,9,7,
  34,32,28,39,49,75,30,52,48,40,52,28,18,17,9,5, 45,21,34,64,56,50,49,45,31,19,12,15,10,7,6,3, 48,23,20,39,36,35,53,21,16,23,13,10,6,1,4,2, 16,15,17,27,25,20,29,11,17,12,16,8,1,1,0,1};
static const u16 H15[] = {
  7,12,18,53,47,76,124,108,89,123,108,119,107,81,122,63, 13,5,16,27,46,36,61,51,42,70,52,83,65,41,59,36, 19,17,15,24,41,34,59,48,40,64,50,78,62,80,56,33, 29,28,25,43,39,63,55,93,76,59,93,72,54,75,50,29,
  52,22,42,40,67,57,95,79,72,57,89,69,49,66,46,27, 77,37,35,66,58,52,91,74,62,48,79,63,90,62,40,38, 125,32,60,56,50,92,78,65,55,87,71,51,73,51,70,30, 109,53,49,94,88,75,66,122,91,73,56,42,64,44,21,25,
  90,43,41,77,73,63,56,92,77,66,47,67,48,53,36,20, 71,34,67,60,58,49,88,76,67,106,71,54,38,39,23,15, 109,53,51,47,90,82,58,57,48,72,57,41,23,27,62,9, 86,42,40,37,70,64,52,43,70,55,42,25,29,18,11,11,
  118,68,30,55,50,46,74,65,49,39,24,16,22,13,14,7, 91,44,39,38,34,63,52,45,31,52,28,19,14,8,9,3, 123,60,58,53,47,43,32,22,37,24,17,12,15,10,2,1, 71,37,34,30,28,20,17,26,21,16,10,6,8,6,2,0};
static const u16 H16[] = {
  1,5,14,44,74,63,110,93,172,149,138,242,225,195,376,17, 3,4,12,20,35,62,53,47,83,75,68,119,201,107,207,9, 15,13,23,38,67,58,103,90,161,72,127,117,110,209,206,16, 45,21,39,69,64,114,99,87,158,140,252,212,199,387,365,26,
  75,36,68,65,115,101,179,164,155,264,246,226,395,382,362,9, 66,30,59,56,102,185,173,265,142,253,232,400,388,378,445,16, 111,54,52,100,184,178,160,133,257,244,228,217,385,366,715,10, 98,48,91,88,165,157,148,261,248,407,397,372,380,889,884,8,
  85,84,81,159,156,143,260,249,427,401,392,383,727,713,708,7, 154,76,73,141,131,256,245,426,406,394,384,735,359,710,352,11, 139,129,67,125,247,233,229,219,393,743,737,720,885,882,439,4, 243,120,118,115,227,223,396,746,742,736,721,712,706,223,436,6,
  202,224,222,218,216,389,386,381,364,888,443,707,440,437,1728,4, 747,211,210,208,370,379,734,723,714,1735,883,877,876,3459,865,2, 377,369,102,187,726,722,358,711,709,866,1734,871,3458,870,434,0, 12,10,7,11,10,17,11,9,13,12,10,7,5,3,1,3};
static const u16 H24[] = {
  15,13,46,80,146,262,248,434,426,669,653,649,621,517,1032,88, 14,12,21,38,71,130,122,216,209,198,327,345,319,297,279,42, 47,22,41,74,68,128,120,221,207,194,182,340,315,295,541,18, 81,39,75,70,134,125,116,220,204,190,178,325,311,293,271,16,
  147,72,69,135,127,118,112,210,200,188,352,323,306,285,540,14, 263,66,129,126,119,114,214,202,192,180,341,317,301,281,262,12, 249,123,121,117,113,215,206,195,185,347,330,308,291,272,520,10, 435,115,111,109,211,203,196,187,353,332,313,298,283,531,381,17,
  427,212,208,205,201,193,186,177,169,320,303,286,268,514,377,16, 335,199,197,191,189,181,174,333,321,305,289,275,521,379,371,11, 668,184,183,179,175,344,331,314,304,290,277,530,383,373,366,10, 652,346,171,168,164,318,309,299,287,276,263,513,375,368,362,6,
  648,322,316,312,307,302,292,284,269,261,512,376,370,364,359,4, 620,300,296,294,288,282,273,266,515,380,374,369,365,361,357,2, 1033,280,278,274,267,264,259,382,378,372,367,363,360,358,356,0, 43,20,19,17,15,13,11,9,7,6,4,7,5,3,1,3};
static const struct { const u8 *len; const u16 *code; int side; } huff_src[15] = {
  {L1,H1,2}, {L2,H2,3}, {L3,H3,3}, {L5,H5,4}, {L6,H6,4}, {L7,H7,6}, {L8,H8,6}, {L9,H9,6}, {L10,H10,8}, {L11,H11,8}, {L12,H12,8}, {L13,H13,16}, {L15,H15,16}, {L16,H16,16}, {L24,H24,16}};
static const i8 tab_src[32] = {-1,0,1,2,-1,3,4,5,6,7,8,9,10,11,-1,12, 13,13,13,13,13,13,13,13, 14,14,14,14,14,14,14,14}; // -1: no data, all zero
static const u8 tab_lin[32] = {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0, 1,2,3,4,6,8,10,13, 4,5,6,7,8,9,11,13};
static const u8 quad_len[16] = {1,4,4,5,4,6,5,6,4,5,5,6,5,6,6,6}, quad_code[16] = {1,5,4,5,6,5,4,4,7,3,6,0,7,2,3,1};
// synthesis window D[0..256] * 65536; D[512-i] = -D[i], but +D[i] when i is a multiple of 64
static const i32 win_d[257] = {
  0,-1,-1,-1,-1,-1,-1,-2,-2,-2,-2,-3,-3,-4,-4,-5,-5,-6,-7,-7,-8,-9,-10,-11,-13,-14,-16,-17,-19,-21,-24,-26,
  -29,-31,-35,-38,-41,-45,-49,-53,-58,-63,-68,-73,-79,-85,-91,-97,-104,-111,-117,-125,-132,-139,-147,-154,-161,-169,-176,-183,-190,-196,-202,-208,
  213,218,222,225,227,228,228,227,224,221,215,208,200,189,177,163,146,127,106,83,57,29,-2,-36,-72,-111,-153,-197,-244,-294,-347,-401,
  -459,-519,-581,-645,-711,-779,-848,-919,-991,-1064,-1137,-1210,-1283,-1356,-1428,-1498,-1567,-1634,-1698,-1759,-1817,-1870,-1919,-1962,-2001,-2032,-2057,-2075,-2085,-2087,-2080,-2063,
  2037,2000,1952,1893,1822,1739,1644,1535,1414,1280,1131,970,794,605,402,185,-45,-288,-545,-814,-1095,-1388,-1692,-2006,-2330,-2663,-3004,-3351,-3705,-4063,-4425,-4788,
  -5153,-5517,-5879,-6237,-6589,-6935,-7271,-7597,-7910,-8209,-8491,-8755,-8998,-9219,-9416,-9585,-9727,-9838,-9916,-9959,-9966,-9935,-9863,-9750,-9592,-9389,-9139,-8840,-8492,-8092,-7640,-7134,
  6574,5959,5288,4561,3776,2935,2037,1082,70,-998,-2122,-3300,-4533,-5818,-7154,-8540,-9975,-11455,-12980,-14548,-16155,-17799,-19478,-21189,-22929,-24694,-26482,-28289,-30112,-31947,-33791,-35640,
  -37489,-39336,-41176,-43006,-44821,-46617,-48390,-50137,-51853,-53534,-55178,-56778,-58333,-59838,-61289,-62684,-64019,-65290,-66494,-67629,-68692,-69679,-70590,-71420,-72169,-72835,-73415,-73908,-74313,-74630,-74856,-74992,
  75038};
#define LSF_L {0,6,12,18,24,30,36,44,54,66,80,96,116,140,168,200,238,284,336,396,464,522,576}
#define LSF_S {0,4,8,12,18,26,36,48,62,80,104,134,174,192}
static const u16 sfb_l[9][23] = { // 44.1 48 32 | 22.05 24 16 | 11.025 12 8 kHz
  {0,4,8,12,16,20,24,30,36,44,52,62,74,90,110,134,162,196,238,288,342,418,576}, {0,4,8,12,16,20,24,30,36,42,50,60,72,88,106,128,156,190,230,276,330,384,576}, {0,4,8,12,16,20,24,30,36,44,54,66,82,102,126,156,194,240,296,364,448,550,576},
  LSF_L, {0,6,12,18,24,30,36,44,54,66,80,96,114,136,162,194,232,278,332,394,464,540,576}, LSF_L, LSF_L, LSF_L, {0,12,24,36,48,60,72,88,108,132,160,192,232,280,336,400,476,566,568,570,572,574,576}};
static const u8 sfb_s[9][14] = {
  {0,4,8,12,16,22,30,40,52,66,84,106,136,192}, {0,4,8,12,16,22,28,38,50,64,80,100,126,192}, {0,4,8,12,16,22,30,42,58,78,104,138,180,192},
  {0,4,8,12,18,24,32,42,56,74,100,132,174,192}, {0,4,8,12,18,26,36,48,62,80,104,136,180,192}, LSF_S, LSF_S, LSF_S, {0,8,16,24,36,52,72,96,124,160,162,164,166,192}};
static const u8 pretab[22] = {0,0,0,0,0,0,0,0,0,0,0,1,1,1,1,2,2,3,3,3,2,0};
static const u8 slen_1[16] = {0,0,0,0,3,1,1,1,2,2,2,3,3,3,4,4}, slen_2[16] = {0,1,2,3,0,1,2,3,1,2,3,1,2,3,2,3};
static const u8 sf_count[7][3][4] = { // scale factors per group: [layout][long, short, mixed]. 0..5: MPEG-2 (3..5: intensity channel), 6: MPEG-1
  {{6,5,5,5},{9,9,9,9},{6,9,9,9}}, {{6,5,7,3},{9,9,12,6},{6,9,12,6}}, {{11,10,0,0},{18,18,0,0},{15,18,0,0}},
  {{7,7,7,0},{12,12,12,0},{6,15,12,0}}, {{6,6,6,3},{12,9,9,6},{6,12,9,6}}, {{8,8,5,0},{15,12,9,0},{6,18,9,0}}, {{6,5,5,5},{9,9,9,9},{8,9,9,9}}};
static const u8 kbps[2][15] = {{0,4,5,6,7,8,10,12,14,16,20,24,28,32,40}, {0,1,2,3,4,5,6,7,8,10,12,14,16,18,20}}; // / 8

// ------------------------------------------------------------------ tables built once
static u16 huff[HUFF_POOL]; static u16 huff_root[15]; static u8 quad[64]; static u32 huff_used; // entry: length<<8 | x<<4 | y, or 0x8000 | next block of 16
static f32 p43[8207], s43[32];                       // n^(4/3); s43[2n+sign] for the frequent small ones
static f32 al_cs[8], al_ca[8], is_l[7], win_l[4][36], win_s[12], syn_w[17][32];
static f32 pre9[18], post9[18], pre3[6], post3[6], tw9[6], dc32[16], dc16[8], dc8[4], dc4[2];

typedef struct {
  u16 part23, big, sfc, end[40]; u8 gg, wsf, bt, mixed, tab[3], sbg[3], r0, r1, pre, scale, c1; // side info; end[] = last line + 1 of each band (for short blocks: band and window)
  u8 nlong, nband; int nz; f32 gain[40];             // nz: everything from here on is zero
} gran;
typedef struct {
  u8 res[RES_SIZE]; int res_len, main_end, nch, tidy; u8 sf[2][40], pos[2][40]; // tidy: frames since a group of four last ran past its end. main_end: first byte of res after the main data of the last frame. pos: intensity position, 255 = none
  gran g[2][2]; int hp[2], ov_sb[2];
  f32 xr[2][576], tmp[576], slot[18][32], ov[2][32][18], hist[2][32][32];
} mp3_t;

static double d_sin(double x) { // argument in radians, used for -pi..4 pi
  while (x > 3.14159265358979323846) x -= 2 * 3.14159265358979323846;
  double t = x, s = x; for (int k = 1; k < 16; k++) { t *= -x * x / (2 * k * (2 * k + 1)); s += t; } return s;
}
static double d_cos(double x) { return d_sin(x + 1.57079632679489661923); }
static double d_sqrt(double x) { double y = 1 + x; for (int i = 0; i < 40; i++) y = .5 * (y + x / y); return y; }
#define PI 3.14159265358979323846

static void huff_put(int root, u32 code, int len, u32 leaf) {
  u32 base = (u32)root; int step = 8, rem = len;
  while (rem > step) { // walk or make the chain of blocks
    u16 *e = &huff[base + ((code >> (rem - step)) & ((1u << step) - 1))]; rem -= step; step = 4;
    if (!*e) { *e = (u16)(0x8000 | huff_used >> 4); huff_used += 16; }
    base = (*e & 0x7FFFu) << 4;
  }
  u32 a = (code & ((1u << rem) - 1)) << (step - rem), n = 1u << (step - rem);
  for (u32 i = 0; i < n; i++) huff[base + a + i] = (u16)leaf;
}
static void build_tables(void) {
  huff_used = 15 * 256;
  for (int t = 0; t < 15; t++) {
    huff_root[t] = (u16)(t * 256); int n = huff_src[t].side;
    for (int i = 0; i < n * n; i++) huff_put(t * 256, huff_src[t].code[i], huff_src[t].len[i], (u32)(huff_src[t].len[i] << 8 | (i / n) << 4 | i % n));
  }
  for (int i = 0; i < 16; i++) for (int k = 0, s = 6 - quad_len[i]; k < 1 << s; k++) quad[(quad_code[i] << s) + k] = (u8)(quad_len[i] << 4 | i);
  double c = 1; for (int i = 1; i < 8207; i++) { for (int k = 0; k < 5; k++) c -= (c * c * c - i) / (3 * c * c); p43[i] = (f32)(i * c); }
  for (int i = 0; i < 16; i++) s43[2 * i] = p43[i], s43[2 * i + 1] = -p43[i];
  static const double ci[8] = {-.6, -.535, -.33, -.185, -.095, -.041, -.0142, -.0037};
  for (int i = 0; i < 8; i++) { double x = ci[i], s = d_sqrt(1 + x * x); al_cs[i] = (f32)(1 / s); al_ca[i] = (f32)(x / s); }
  for (int i = 0; i < 7; i++) { double s = d_sin(i * PI / 12), k = d_cos(i * PI / 12); is_l[i] = (f32)(s / (s + k)); }
  for (int i = 0; i < 36; i++) {
    double n = d_sin(PI / 36 * (i + .5));
    if (i < 12) win_s[i] = (f32)d_sin(PI / 12 * (i + .5));
    win_l[0][i] = (f32)n;
    win_l[1][i] = (f32)(i < 18 ? n : i < 24 ? 1 : i < 30 ? d_sin(PI / 12 * (i - 18 + .5)) : 0);
    win_l[3][i] = (f32)(i < 6 ? 0 : i < 12 ? d_sin(PI / 12 * (i - 6 + .5)) : i < 18 ? 1 : n);
  }
  for (int n = 0; n < 9; n++) { double a = PI * (4 * n + 1) / 72, b = PI * n / 18; pre9[2 * n] = (f32)d_cos(a); pre9[2 * n + 1] = (f32)d_sin(a); post9[2 * n] = (f32)d_cos(b); post9[2 * n + 1] = (f32)d_sin(b); }
  for (int n = 0; n < 3; n++) { double a = PI * (4 * n + 1) / 24, b = PI * n / 6; pre3[2 * n] = (f32)d_cos(a); pre3[2 * n + 1] = (f32)d_sin(a); post3[2 * n] = (f32)d_cos(b); post3[2 * n + 1] = (f32)d_sin(b); }
  for (int i = 0; i < 3; i++) { int m = 1 << i; tw9[2 * i] = (f32)d_cos(2 * PI * m / 9); tw9[2 * i + 1] = (f32)d_sin(2 * PI * m / 9); }
  for (int i = 0; i < 16; i++) dc32[i] = (f32)(.5 / d_cos(PI * (2 * i + 1) / 64));
  for (int i = 0; i < 8; i++) dc16[i] = (f32)(.5 / d_cos(PI * (2 * i + 1) / 32));
  for (int i = 0; i < 4; i++) dc8[i] = (f32)(.5 / d_cos(PI * (2 * i + 1) / 16));
  for (int i = 0; i < 2; i++) dc4[i] = (f32)(.5 / d_cos(PI * (2 * i + 1) / 8));
  #define D(i) ((f32)((i) <= 256 ? win_d[i] : ((i) & 63) ? -win_d[512 - (i)] : win_d[512 - (i)]) * (1.f / 65536))
  for (int j = 0; j < 17; j++) for (int i = 0; i < 8; i++) { // order used by synth()
    f32 *w = &syn_w[j][4 * i]; w[0] = D(j + 64 * i); w[1] = -D(j + 64 * i + 32); w[2] = -D(32 - j + 64 * i); w[3] = -D(64 - j + 64 * i);
  }
  #undef D
}

// ------------------------------------------------------------------ bits
typedef struct __attribute__((packed)) { u32 v; } u32_any;
static inline u32 peek(const u8 *p, u32 pos) { return __builtin_bswap32(((const u32_any *)(p + (pos >> 3)))->v) << (pos & 7); } // the next bits at the top, 25 of them valid
static inline u32 take(const u8 *p, u32 *pos, int n) { u32 v = peek(p, *pos) >> 1 >> (31 - n); *pos += (u32)n; return v; } // n 0..25

// ------------------------------------------------------------------ frame header
typedef struct { int lsf, sr_i, rate, nch, mode_ext, crc, bytes, side; } hdr;
static bool header(const u8 *p, hdr *h) {
  if (p[0] != 0xFF || (p[1] & 0xE0) != 0xE0 || (p[1] & 6) != 2) return false;
  int ver = p[1] >> 3 & 3, br = p[2] >> 4, sr = p[2] >> 2 & 3; // ver 0: 2.5, 2: MPEG-2, 3: MPEG-1
  if (ver == 1 || br == 0 || br == 15 || sr == 3 || (p[3] & 3) == 2) return false;
  static const u16 r[3] = {44100, 48000, 32000};
  int down = ver == 3 ? 0 : ver == 2 ? 1 : 2;
  h->lsf = down > 0; h->sr_i = 3 * down + sr; h->rate = r[sr] >> down; h->crc = !(p[1] & 1);
  h->nch = p[3] >> 6 == 3 ? 1 : 2; h->mode_ext = p[3] >> 6 == 1 ? p[3] >> 4 & 3 : 0; // bit 0 intensity, bit 1 mid/side
  h->bytes = (int)((u32)(h->lsf ? 72 : 144) * kbps[h->lsf][br] * 8000u / (u32)h->rate) + (p[2] >> 1 & 1);
  h->side = h->lsf ? (h->nch == 1 ? 9 : 17) : (h->nch == 1 ? 17 : 32);
  return h->bytes >= 4 + 2 * h->crc + h->side;
}
int mp3_sync(const u8 *p, int len) {
  int i = 0, maybe = -1; hdr h, n;
  if (len >= 10 && p[0] == 'I' && p[1] == 'D' && p[2] == '3') { // step over an ID3v2 tag that lies completely in the buffer
    i = 10 + ((p[6] & 127) << 21 | (p[7] & 127) << 14 | (p[8] & 127) << 7 | (p[9] & 127)); if (i > len) return -1;
  }
  for (; i + 4 <= len; i++) {
    if (p[i] != 0xFF || !header(p + i, &h)) continue;
    if (i + h.bytes + 4 > len) { if (maybe < 0) maybe = i; continue; } // cannot be checked here: only when nothing better follows
    if (header(p + i + h.bytes, &n) && n.sr_i == h.sr_i) return i;
  }
  return maybe;
}

// ------------------------------------------------------------------ side information
static bool side_info(const u8 *p, const hdr *h, gran g[2][2], u32 *back, u32 scfsi[2]) {
  u32 b = 0; int ng = h->lsf ? 1 : 2; bool ok = true;
  *back = take(p, &b, h->lsf ? 8 : 9); b += h->lsf ? (h->nch == 1 ? 1 : 2) : (h->nch == 1 ? 5 : 3);
  for (int c = 0; c < h->nch; c++) scfsi[c] = h->lsf ? 0 : take(p, &b, 4);
  for (int gr = 0; gr < ng; gr++) for (int c = 0; c < h->nch; c++) {
    gran *q = &g[gr][c];
    q->part23 = (u16)take(p, &b, 12); q->big = (u16)take(p, &b, 9); q->gg = (u8)take(p, &b, 8); q->sfc = (u16)take(p, &b, h->lsf ? 9 : 4); q->wsf = (u8)take(p, &b, 1);
    q->bt = q->mixed = 0; q->sbg[0] = q->sbg[1] = q->sbg[2] = 0;
    if (q->wsf) {
      q->bt = (u8)take(p, &b, 2); q->mixed = (u8)take(p, &b, 1); q->tab[0] = (u8)take(p, &b, 5); q->tab[1] = (u8)take(p, &b, 5); q->tab[2] = 0;
      for (int i = 0; i < 3; i++) q->sbg[i] = (u8)take(p, &b, 3);
      ok &= q->bt != 0;
    } else { for (int i = 0; i < 3; i++) q->tab[i] = (u8)take(p, &b, 5); q->r0 = (u8)take(p, &b, 4); q->r1 = (u8)take(p, &b, 3); }
    q->pre = h->lsf ? 0 : (u8)take(p, &b, 1); q->scale = (u8)take(p, &b, 1); q->c1 = (u8)take(p, &b, 1);
    ok &= q->big <= 288;
  }
  return ok;
}

// ------------------------------------------------------------------ scale factors, band layout and gains
static inline f32 pow2q(int q) { // 2^(q/4)
  static const f32 m[4] = {1.f, 1.189207115f, 1.414213562f, 1.681792831f}; union { u32 u; f32 f; } v = {.u = (u32)((q >> 2) + 127) << 23}; return v.f * m[q & 3];
}
static u32 scale_factors(mp3_t *s, const hdr *h, gran *g, int ch, int gr, u32 scfsi, const u8 *buf, u32 pos) {
  int kind = g->bt != 2 ? 0 : g->mixed ? 2 : 1, layout = 6, len[4]; u32 v = g->sfc; bool is = h->lsf && ch == 1 && (h->mode_ext & 1);
  if (!h->lsf) { len[0] = len[1] = slen_1[v]; len[2] = len[3] = slen_2[v]; }
  else if (!is) {
    if (v < 400) { layout = 0; len[0] = (int)(v >> 4) / 5; len[1] = (int)(v >> 4) % 5; len[2] = v >> 2 & 3; len[3] = v & 3; }
    else if (v < 500) { v -= 400; layout = 1; len[0] = (int)(v >> 2) / 5; len[1] = (int)(v >> 2) % 5; len[2] = v & 3; len[3] = 0; }
    else { v -= 500; layout = 2; len[0] = (int)v / 3; len[1] = (int)v % 3; len[2] = len[3] = 0; g->pre = 1; }
  } else {
    v >>= 1; len[3] = 0;
    if (v < 180) { layout = 3; len[0] = (int)v / 36; len[1] = (int)v % 36 / 6; len[2] = (int)v % 6; }
    else if (v < 244) { v -= 180; layout = 4; len[0] = v >> 4 & 3; len[1] = v >> 2 & 3; len[2] = v & 3; }
    else { v -= 244; layout = 5; len[0] = (int)v / 3; len[1] = (int)v % 3; len[2] = 0; }
  }
  u8 *sf = s->sf[ch], *ip = s->pos[ch]; int n = 0;
  for (int k = 0; k < 4; k++) {
    int cnt = sf_count[layout][kind][k]; u32 none = h->lsf ? (len[k] ? (1u << len[k]) - 1 : 255) : 7;
    if (gr == 1 && kind == 0 && (scfsi >> (3 - k) & 1)) { n += cnt; continue; } // shared with granule 0
    for (int i = 0; i < cnt; i++, n++) { u32 x = take(buf, &pos, len[k]); sf[n] = (u8)x; ip[n] = x == none ? 255 : (u8)x; }
  }
  // bands: long ones, then for short blocks three windows per band
  const u16 *bl = sfb_l[h->sr_i]; const u8 *bs = sfb_s[h->sr_i]; int b = 0, base = g->gg - 210 + 60, sh = g->scale ? 2 : 1; // +60: full scale is 32768
  g->nlong = kind == 0 ? 22 : kind == 1 ? 0 : h->lsf ? 6 : 8;
  for (; b < g->nlong; b++) {
    int f = b < 21 ? sf[b] : 0; if (g->pre) f += pretab[b];
    g->end[b] = bl[b + 1]; g->gain[b] = pow2q(base - (f << sh));
  }
  if (kind) for (int i = kind == 1 ? 0 : 3, e = 3 * bs[i]; i < 13; i++) for (int w = 0; w < 3; w++, b++) {
    e += bs[i + 1] - bs[i]; g->end[b] = (u16)e; g->gain[b] = pow2q(base - 8 * g->sbg[w] - ((i < 12 ? sf[b] : 0) << sh));
  }
  g->nband = (u8)b; return pos;
}

// ------------------------------------------------------------------ Huffman decoding and requantizing in one pass
static bool spectrum(const hdr *h, gran *g, const u8 *buf, u32 pos, u32 end, f32 *xr, int *tidy) { // false: the big values do not fit in their bits, so these are not the right bits
  int big = 2 * g->big, e[3], i = 0, b = 0, be = g->end[0], nz = 0; f32 gain = g->gain[0];
  if (g->wsf) { e[0] = g->bt == 2 ? 3 * sfb_s[h->sr_i][3] : sfb_l[h->sr_i][8]; e[1] = 576; }
  else { int a = g->r0 + 1, c = a + g->r1 + 1; e[0] = sfb_l[h->sr_i][a]; e[1] = sfb_l[h->sr_i][c > 22 ? 22 : c]; }
  e[2] = big; if (e[0] > big) e[0] = big; if (e[1] > big) e[1] = big;
  #define NEXT_BAND() while (i >= be) { b++; be = g->end[b]; gain = g->gain[b]; }
  for (int r = 0; r < 3; r++) {
    int n = e[r], t = g->tab[r], lin = tab_lin[t];
    if (tab_src[t] < 0) { for (; i < n; i++) xr[i] = 0; continue; }
    const u16 *root = huff + huff_root[tab_src[t]];
    while (i < n && pos < end) {
      NEXT_BAND();
      u32 w = peek(buf, pos), v = root[w >> 24];
      for (int k = 8; v & 0x8000; k += 4) v = huff[((v & 0x7FFF) << 4) + (w << k >> 28)];
      u32 len = v >> 8, x = v >> 4 & 15, y = v & 15; pos += len; w <<= len;
      if (!(v & 255)) { xr[i] = xr[i + 1] = 0; i += 2; continue; }
      if (lin && (x == 15 || y == 15)) {
        if (x == 15) x += take(buf, &pos, lin);
        f32 fx = 0, fy = 0;
        if (x) fx = take(buf, &pos, 1) ? -p43[x] : p43[x];
        if (y == 15) y += take(buf, &pos, lin);
        if (y) fy = take(buf, &pos, 1) ? -p43[y] : p43[y];
        xr[i] = fx * gain; xr[i + 1] = fy * gain;
      } else {
        u32 nx = x != 0, ny = y != 0, sx = w >> 31 & nx; w <<= nx; pos += nx + ny;
        xr[i] = s43[2 * x + sx] * gain; xr[i + 1] = s43[2 * y + (w >> 31 & ny)] * gain;
      }
      i += 2; nz = i;
    }
    if (i < n) break; // data ended early: broken stream
  }
  bool ok = i >= big && (!big || pos <= end);
  if (ok) while (i <= 572 && pos < end) { // values 0 and +-1 in fours
    u32 w = peek(buf, pos), v;
    if (g->c1) { v = 15 - (w >> 28); w <<= 4; pos += 4; } else { u32 q = quad[w >> 26]; v = q & 15; w <<= q >> 4; pos += q >> 4; }
    for (int k = 0; k < 4; k++, i++) {
      if (!(k & 1)) NEXT_BAND();
      if (v & (8u >> k)) { xr[i] = (w >> 31) ? -gain : gain; w <<= 1; pos++; } else xr[i] = 0;
    }
    if (pos > end) { i -= 4; ok = *tidy < 50; *tidy = 0; break; } // ran past the end: these four are not real. Some encoders do that; from one that never did, it means wrong bits
    if (v) nz = i;
  }
  g->nz = nz; for (i = nz; i < 576; i++) xr[i] = 0;
  return ok;
}

// ------------------------------------------------------------------ stereo
static void mid_side(f32 *l, f32 *r, int a, int b) {
  for (int i = a; i < b; i++) { f32 m = l[i] * .70710678f, s = r[i] * .70710678f; l[i] = m + s; r[i] = m - s; }
}
static void stereo(mp3_t *s, const hdr *h, gran *gl, gran *gr) {
  f32 *l = s->xr[0], *r = s->xr[1]; bool ms = h->mode_ext & 2; int nz = gl->nz > gr->nz ? gl->nz : gr->nz;
  if (!(h->mode_ext & 1)) { if (ms) { mid_side(l, r, 0, nz); gl->nz = gr->nz = nz; } return; }
  bool found[3] = {false, false, false}; // intensity is used above the last nonzero line of the right channel, for each window alone
  for (int b = gr->nband - 1; b >= 0; b--) {
    int a = b ? gr->end[b - 1] : 0, e = gr->end[b], w = 0, src = b; bool shrt = b >= gr->nlong, f;
    if (shrt) { w = (b - gr->nlong) % 3; if (b >= gr->nband - 3) src = b - 3; f = found[w]; }
    else { if (b == 21) src = 20; f = found[0] || found[1] || found[2]; }
    for (int i = a; !f && i < e && i < gr->nz; i++) f = r[i] != 0;
    found[w] |= f;
    u32 p = s->pos[1][src];
    if (f || p >= (h->lsf ? 32u : 7u)) { if (ms) mid_side(l, r, a, e); continue; }
    f32 kl, kr;
    if (!h->lsf) { kl = is_l[p]; kr = 1.f - kl; }
    else { f32 k = pow2q(-(int)((p + 1) >> 1) * (gr->sfc & 1 ? 2 : 1)); kl = p & 1 ? k : 1.f; kr = p & 1 ? 1.f : k; }
    for (int i = a; i < e; i++) { f32 x = l[i]; l[i] = x * kl; r[i] = x * kr; }
  }
  gl->nz = gr->nz = nz;
}

// ------------------------------------------------------------------ short blocks: windows side by side -> interleaved; alias reduction
static void reorder(gran *g, f32 *x, f32 *tmp) {
  int b = g->nlong, a = b ? g->end[b - 1] : 0, first = a;
  for (; b < g->nband && a < g->nz; b += 3) {
    int n = g->end[b] - a; const f32 *p = x + a; f32 *q = tmp + a;
    for (int k = 0; k < n; k++, p++, q += 3) { q[0] = p[0]; q[1] = p[n]; q[2] = p[2 * n]; }
    a += 3 * n;
  }
  for (int i = first; i < a; i++) x[i] = tmp[i];
  if (a > g->nz) g->nz = a;
}
static void alias(f32 *x, int borders) {
  for (int sb = 1; sb <= borders; sb++) { f32 *u = x + 18 * sb - 1, *d = x + 18 * sb; for (int i = 0; i < 8; i++, u--, d++) { f32 a = *u, b = *d; *u = a * al_cs[i] - b * al_ca[i]; *d = b * al_cs[i] + a * al_ca[i]; } }
}

// ------------------------------------------------------------------ IMDCT through a DCT-IV of half the length, that through a complex FFT of a quarter (9 or 3 points)
#define FFT3(r0, i0, r1, i1, r2, i2) do { \
  f32 sr = r1 + r2, si = i1 + i2, dr = (r1 - r2) * .866025404f, di = (i1 - i2) * .866025404f, tr = r0 - .5f * sr, ti = i0 - .5f * si; \
  r0 += sr; i0 += si; r1 = tr + di; i1 = ti - dr; r2 = tr - di; i2 = ti + dr; } while (0)
#define ROT(r, i, c, s) do { f32 t_ = r * (c) + i * (s); i = i * (c) - r * (s); r = t_; } while (0) // times e^-j
static void imdct36(const f32 *x, f32 *ov, f32 *out, const f32 *w) { // 18 lines -> 18 samples at out[32 n], overlap kept
  f32 re[9], im[9], d[18];
  for (int n = 0; n < 9; n++) { f32 a = x[2 * n], b = x[17 - 2 * n], c = pre9[2 * n], s = pre9[2 * n + 1]; re[n] = a * c + b * s; im[n] = b * c - a * s; }
  for (int n = 0; n < 3; n++) FFT3(re[n], im[n], re[n + 3], im[n + 3], re[n + 6], im[n + 6]);
  ROT(re[4], im[4], tw9[0], tw9[1]); ROT(re[5], im[5], tw9[2], tw9[3]); ROT(re[7], im[7], tw9[2], tw9[3]); ROT(re[8], im[8], tw9[4], tw9[5]);
  for (int n = 0; n < 9; n += 3) FFT3(re[n], im[n], re[n + 1], im[n + 1], re[n + 2], im[n + 2]);
  for (int k = 0; k < 9; k++) { int n = k / 3 + k % 3 * 3; f32 a = re[n], b = im[n], c = post9[2 * k], s = post9[2 * k + 1]; d[2 * k] = a * c + b * s; d[17 - 2 * k] = a * s - b * c; }
  for (int i = 0; i < 9; i++) {
    f32 a = d[9 + i], b = d[8 - i];
    out[32 * i] = ov[i] + a * w[i]; out[32 * (17 - i)] = ov[17 - i] - a * w[17 - i];
    ov[i] = -b * w[18 + i]; ov[17 - i] = -b * w[35 - i];
  }
}
static void imdct12x3(const f32 *x, f32 *ov, f32 *out) { // three short windows
  f32 y[36]; for (int i = 0; i < 36; i++) y[i] = 0;
  for (int w = 0; w < 3; w++) {
    f32 re[3], im[3], d[6], *o = y + 6 + 6 * w;
    for (int n = 0; n < 3; n++) { f32 a = x[w + 6 * n], b = x[w + 3 * (5 - 2 * n)], c = pre3[2 * n], s = pre3[2 * n + 1]; re[n] = a * c + b * s; im[n] = b * c - a * s; }
    FFT3(re[0], im[0], re[1], im[1], re[2], im[2]);
    for (int k = 0; k < 3; k++) { f32 c = post3[2 * k], s = post3[2 * k + 1]; d[2 * k] = re[k] * c + im[k] * s; d[5 - 2 * k] = re[k] * s - im[k] * c; }
    for (int i = 0; i < 3; i++) { f32 a = d[3 + i], b = d[2 - i]; o[i] += a * win_s[i]; o[5 - i] -= a * win_s[5 - i]; o[6 + i] -= b * win_s[6 + i]; o[11 - i] -= b * win_s[11 - i]; }
  }
  for (int i = 0; i < 18; i++) { out[32 * i] = ov[i] + y[i]; ov[i] = y[18 + i]; }
}
static void hybrid(mp3_t *s, const gran *g, int ch) { // xr -> slot[time][subband]
  f32 *x = s->xr[ch]; int sbs = (g->nz + 17) / 18, nl = g->bt != 2 ? 32 : g->nlong ? g->end[g->nlong - 1] / 18 : 0;
  if (nl > 1 && sbs > 0) { int n = sbs < nl ? sbs : nl - 1; alias(x, n); if (sbs < nl) sbs++; } // spreads 8 lines into the next subband
  int top = sbs > s->ov_sb[ch] ? sbs : s->ov_sb[ch]; s->ov_sb[ch] = sbs;
  for (int sb = 0; sb < 32; sb++) {
    f32 *o = &s->slot[0][sb], *ov = s->ov[ch][sb];
    if (sb >= top) { for (int i = 0; i < 18; i++) o[32 * i] = 0; continue; }
    if (sb >= sbs) for (int i = 0; i < 18; i++) { o[32 * i] = ov[i]; ov[i] = 0; } // only the tail of the granule before
    else if (sb < nl) imdct36(x + 18 * sb, ov, o, win_l[g->bt == 2 || (g->mixed && sb < 2) ? 0 : g->bt]);
    else imdct12x3(x + 18 * sb, ov, o);
    if (sb & 1) for (int i = 1; i < 18; i += 2) o[32 * i] = -o[32 * i]; // every second subband runs backwards
  }
}

// ------------------------------------------------------------------ polyphase synthesis: DCT-II by halving (80 multiplications), then the 512 point window
static inline __attribute__((always_inline)) void dct4(f32 a, f32 b, f32 c, f32 d, f32 *o, int st) {
  f32 p = a + d, q = b + c, r = (a - d) * dc4[0], t = (b - c) * dc4[1], u = (r - t) * .70710678f;
  o[0] = p + q; o[2 * st] = (p - q) * .70710678f; o[st] = r + t + u; o[3 * st] = u;
}
static void dct8(const f32 *x, f32 *o, int st) { // o[k * st] = sum x[n] cos(pi (2n+1) k / 16)
  f32 h[4];
  dct4(x[0] + x[7], x[1] + x[6], x[2] + x[5], x[3] + x[4], o, 2 * st);
  dct4((x[0] - x[7]) * dc8[0], (x[1] - x[6]) * dc8[1], (x[2] - x[5]) * dc8[2], (x[3] - x[4]) * dc8[3], h, 1);
  o[st] = h[0] + h[1]; o[3 * st] = h[1] + h[2]; o[5 * st] = h[2] + h[3]; o[7 * st] = h[3];
}
static void dct16(const f32 *x, f32 *o, int st) {
  f32 u[8], v[8], h[8];
  for (int i = 0; i < 8; i++) { f32 a = x[i], b = x[15 - i]; u[i] = a + b; v[i] = (a - b) * dc16[i]; }
  dct8(u, o, 2 * st); dct8(v, h, 1);
  for (int k = 0; k < 7; k++) o[(2 * k + 1) * st] = h[k] + h[k + 1];
  o[15 * st] = h[7];
}
static void dct32(const f32 *x, f32 *o) {
  f32 u[16], v[16], h[16];
  for (int i = 0; i < 16; i++) { f32 a = x[i], b = x[31 - i]; u[i] = a + b; v[i] = (a - b) * dc32[i]; }
  dct16(u, o, 2); dct16(v, h, 1);
  for (int k = 0; k < 15; k++) o[2 * k + 1] = h[k] + h[k + 1];
  o[31] = h[15];
}
static inline i16 to16(f32 x) { // round and clip: with 1.5 * 2^23 added the low mantissa bits are the integer, and the bit patterns sort like the numbers
  union { f32 f; i32 i; } v = {.f = x + 12582912.f}; i32 b = v.i;
  if (b < 0x4B400000 - 32768) b = 0x4B400000 - 32768;
  if (b > 0x4B400000 + 32767) b = 0x4B400000 + 32767;
  return (i16)(b & 0xFFFF);
}
#ifdef MP3_TAP
static f32 mp3_tap[1152 * 2]; static i16 *mp3_tap_base;
#define OUT(p, v) do { f32 v_ = (v); *(p) = to16(v_); mp3_tap[(p) - mp3_tap_base] = v_; } while (0)
#else
#define OUT(p, v) (*(p) = to16(v))
#endif
static void synth(mp3_t *s, int ch, const f32 *in, i16 *pcm, int nch) { // 32 subband samples -> 32 output samples
  f32 c[32]; int p = s->hp[ch] = (s->hp[ch] - 1) & 15; f32 (*h)[32] = s->hist[ch];
  dct32(in, c); for (int i = 0; i < 32; i++) h[i][p] = h[i][p + 16] = c[i]; // each row holds the last 16 values, newest first, twice
  const f32 *a = h[16] + p, *b = h[0] + p, *w = syn_w[0]; f32 s0 = 0, s1 = 0;
  for (int i = 0; i < 16; i += 2, w += 4) { s0 += a[i] * w[0] + a[i + 1] * w[1]; s1 += b[i + 1] * syn_w[16][2 * i + 1]; }
  OUT(pcm, s0); OUT(pcm + 16 * nch, s1);
  for (int j = 1; j < 16; j++) { // samples j and 32-j use the same 16 history values
    a = h[16 + j] + p; b = h[16 - j] + p; w = syn_w[j];
    f32 x = a[0], y = b[1], p0 = x * w[0], p1 = y * w[1], q0 = x * w[2], q1 = y * w[3];
    x = a[2]; y = b[3]; f32 p2 = x * w[4], p3 = y * w[5], q2 = x * w[6], q3 = y * w[7];
    #define TAP2(k) x = a[k]; y = b[k + 1]; p0 += x * w[2*k]; p1 += y * w[2*k+1]; q0 += x * w[2*k+2]; q1 += y * w[2*k+3]; \
                    x = a[k + 2]; y = b[k + 3]; p2 += x * w[2*k+4]; p3 += y * w[2*k+5]; q2 += x * w[2*k+6]; q3 += y * w[2*k+7];
    TAP2(4) TAP2(8) TAP2(12)
    OUT(pcm + j * nch, p0 + p1 + (p2 + p3)); OUT(pcm + (32 - j) * nch, q0 + q1 + (q2 + q3));
  }
}

// ------------------------------------------------------------------ interface
u32 mp3_state_size(void) { return sizeof(mp3_t); }
void mp3_init(void *st) { static bool built; if (!built) { build_tables(); built = true; } memset(st, 0, sizeof(mp3_t)); }

int mp3_decode(void *st, const u8 *p, int len, i16 *pcm, mp3_info *info) {
  mp3_t *s = st; hdr h; u8 side[40]; u32 back, scfsi[2] = {0, 0};
  if (len < 4) return 0;
  if (!header(p, &h)) { s->res_len = s->main_end = 0; return -1; } // the caller skips data: what is in the reservoir no longer precedes the next frame
  int ng = h.lsf ? 1 : 2, head = 4 + 2 * h.crc, n = h.bytes - head - h.side;
  *info = (mp3_info){h.rate, h.nch, h.bytes, 576 * ng};
  if (len < h.bytes) return 0;
  memset(side, 0, sizeof side); memcpy(side, p + head, (size_t)h.side);
  bool ok = side_info(side, &h, s->g, &back, scfsi);
  if (h.nch > s->nch) { s->hp[1] = s->hp[0]; s->ov_sb[1] = s->ov_sb[0]; memcpy(s->ov[1], s->ov[0], sizeof s->ov[0]); memcpy(s->hist[1], s->hist[0], sizeof s->hist[0]); } // mono until now: the right side sounded like the left
  s->nch = h.nch;
  if (s->res_len > RES_KEEP) { int d = s->res_len - RES_KEEP; memmove(s->res, s->res + d, RES_KEEP); s->res_len = RES_KEEP; s->main_end = s->main_end > d ? s->main_end - d : 0; }
  int from = s->res_len - (int)back; // main data of this frame starts here
  if (ok && from >= 0 && from < s->main_end) { s->res_len = 0; ok = false; } // inside the data of the frame before: the stream was cut here
  ok &= from >= 0;
  u32 pos = ok ? (u32)from * 8 : 0, need = pos;
  memcpy(s->res + s->res_len, p + head + h.side, (size_t)n); s->res_len += n; memset(s->res + s->res_len, 0, 64);
  for (int gr = 0; gr < ng; gr++) for (int c = 0; c < h.nch; c++) need += s->g[gr][c].part23;
  ok &= need <= (u32)s->res_len * 8; s->main_end = ok ? (int)((need + 7) >> 3) : 0;
  #ifdef MP3_TAP
  mp3_tap_base = pcm;
  #endif
  for (int gr = 0; gr < ng; gr++) {
    gran *g = s->g[gr];
    for (int c = 0; c < h.nch && ok; c++) {
      u32 end = pos + g[c].part23;
      ok = spectrum(&h, &g[c], s->res, scale_factors(s, &h, &g[c], c, gr, scfsi[c], s->res, pos), end, s->xr[c], &s->tidy); pos = end;
      if (!ok) s->main_end = 0; // the lengths may be wrong too
    }
    if (!ok) for (int c = 0; c < h.nch; c++) { g[c].nz = 0; g[c].bt = g[c].mixed = 0; g[c].nlong = 22; memset(s->xr[c], 0, sizeof s->xr[c]); }
    if (ok && h.nch == 2 && h.mode_ext) stereo(s, &h, &g[0], &g[1]);
    for (int c = 0; c < h.nch; c++) {
      if (g[c].bt == 2) reorder(&g[c], s->xr[c], s->tmp);
      hybrid(s, &g[c], c);
      for (int t = 0; t < 18; t++) synth(s, c, s->slot[t], pcm + (576 * gr + 32 * t) * h.nch + c, h.nch);
    }
  }
  if (ok && s->tidy < 50) s->tidy++;
  return h.bytes;
}
