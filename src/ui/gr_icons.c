#include "ui/gr_icons.h"
#include "base/gr_map.h"
#include "base/gr_vec.h"
#include <stdlib.h>

/* The logo, from assets/greedy_logo.svg */
static const char* const kLogo[] = {
    "M603.65,478.66c-7.33,6.85-19.27,15.18-27.33,21.5-1.18,50.26,62.2,80.14,110.54,56.59,19.02-6.83,24.81,13.06,20.4,25.96"
    "-16.32,73.42-121.79,95.79-187.02,57.76-42.26-21.16-70.76-56.84-94.12-93.2,2.38,55.03-9.11,124.35-71.26,149.5"
    "-33.49,15.82-75.46,15.48-109.64,1.21-15.65-6.39-32.48-20.9-24.34-32.74,1.74-2.53,5.2-5.7,8.37-7.09,24.49-10.73,"
    "38.26-18.52,46.71-43.22,6.91-22.63,7.31-46.63,5.25-69.91-29.86,56.75-85.87,112.06-161.04,113.85-52.47,2.04-100.43"
    "-24.88-117.27-69.73-4.24-11.3-4.89-28.15,5.35-32.54,10.22-4.39,19.49,4.77,39.67,7.47,46.05,7.22,84.77-24.52,87.52"
    "-64.03-30.14-27.21-68.97-60.14-85.19-95.97-42.82-87.33-28.24-194.35,27.67-272.25,50.27-70.05,272.03-234.62,491.1"
    "-40.04,8.96,7.96,20.04,18.36,28.96,26.35,4.26,5.59,14.18,18.87,17.46,24.84,6.32,8.49,15.2,28.59,19.18,38.18,1.76,"
    "4.05-3.63,8.08-6.83,9.53-7.35,3.15-70.56,31.7-79.69,35.6-5.12,2.28-10.45.41-13.17-3.66-5.74-8.59-11.27-17.19-19.14"
    "-24.37C304.63,5.74,20.74,299.04,259.61,440.81c92.54,54.92,229.21,30.61,273.51-61.25-5.6-5.75-98.35-1.5-109.46-2.88"
    "-3.81,0-7.39-2.62-7.41-6.37,0,0-.39-65.46-.39-65.46-.77-9.45,11.38-9.2,18.96-9.83,0,0,197.64.26,197.64.26,11.77.01,"
    "23.64,4.45,31.14,11.7,17.2,18.57,12.56,45.59,7.63,67.39C661.88,414.1,635.73,450.33,603.65,478.66Z",
    "M257.24,293.29s43.12,23.63,65.3,34.25c-4.28,35.55,60.18,33.47,60.18,33.47-1.43,3.3-.46,7.29-2.71,9.6"
    "C319.74,432.13,225.22,364.57,257.24,293.29Z",
};

/* Caption buttons: a 10×10 grid with 1-unit lines, snapped to pixels */
static const char* const kMinimize[] = { "M.5 5H9.5" };
static const char* const kMaximize[] = { "M.5 .5H9.5V9.5H.5Z" };
static const char* const kRestore[]  = { "M.5 2.5H7.5V9.5H.5Z", "M2.5 2.5V.5H9.5V7.5H7.5" };
static const char* const kClose[]    = { "M.5 .5L9.5 9.5", "M9.5 .5L.5 9.5" };
static const char* const kCheck[]    = { "M1 5.2L3.8 8L9 2" };
static const char* const kUndock[]   = { "M4.5 1.5H.5V9.5H8.5V5.5", "M6.5 .5H9.5V3.5", "M9.5 .5L5 5" };
static const char* const kDock[]     = { "M.5 .5H9.5V9.5H.5Z", "M6.5 .5V9.5", "M7.5 2.5H8.5", "M7.5 4.5H8.5" };

/* Panel icons: a 16x16 grid, one family: 1.5-unit lines with round ends, or solid where a solid reads better
   (the pointer, alignment, transport) */
static const char* const k_EYE[] = { "M1.3 8C2.8 5.2 5.2 3.6 8 3.6S13.2 5.2 14.7 8C13.2 10.8 10.8 12.4 8 12.4S2.8 10.8 1.3 8Z", "M5.9 8a2.1 2.1 0 1 0 4.2 0a2.1 2.1 0 1 0 -4.2 0" };
static const char* const k_EYE_OFF[] = { "M6.3 3.8A7 7 0 0 1 8 3.6C10.8 3.6 13.2 5.2 14.7 8A10.6 10.6 0 0 1 12.8 10.4", "M10 12.1A6.6 6.6 0 0 1 8 12.4C5.2 12.4 2.8 10.8 1.3 8A10.6 10.6 0 0 1 3.9 5", "M2.4 2.4L13.6 13.6" };
static const char* const k_LOCK[] = { "M4 7.2H12A1.1 1.1 0 0 1 13.1 8.3V12.7A1.1 1.1 0 0 1 12 13.8H4A1.1 1.1 0 0 1 2.9 12.7V8.3A1.1 1.1 0 0 1 4 7.2Z", "M5 7.2V5.2A3 3 0 0 1 11 5.2V7.2", "M8 9.8V11.2" };
static const char* const k_UNLOCK[] = { "M4 7.2H12A1.1 1.1 0 0 1 13.1 8.3V12.7A1.1 1.1 0 0 1 12 13.8H4A1.1 1.1 0 0 1 2.9 12.7V8.3A1.1 1.1 0 0 1 4 7.2Z", "M5 7.2V5.2A3 3 0 0 1 10.8 4.1" };
static const char* const k_TRASH[] = { "M2.4 4.2H13.6", "M5.8 4.2V2.9A1 1 0 0 1 6.8 1.9H9.2A1 1 0 0 1 10.2 2.9V4.2", "M3.8 4.2L4.4 12.9A1.3 1.3 0 0 0 5.7 14.1H10.3A1.3 1.3 0 0 0 11.6 12.9L12.2 4.2", "M6.6 7.2V11", "M9.4 7.2V11" };
static const char* const k_ARROW_UP[] = { "M8 13.4V3", "M3.6 7.2L8 2.8L12.4 7.2" };
static const char* const k_ARROW_DOWN[] = { "M8 2.6V13", "M3.6 8.8L8 13.2L12.4 8.8" };
static const char* const k_GROUP[] = { "M3.2 2H9A1.2 1.2 0 0 1 10.2 3.2V9A1.2 1.2 0 0 1 9 10.2H3.2A1.2 1.2 0 0 1 2 9V3.2A1.2 1.2 0 0 1 3.2 2Z", "M12.8 5.8A1.2 1.2 0 0 1 14 7V12.8A1.2 1.2 0 0 1 12.8 14H7A1.2 1.2 0 0 1 5.8 12.8" };
static const char* const k_POINTER[] = { "M3.6 1.6V13.2L6.5 10.5L8.5 14.9L10.5 14L8.5 9.7H12.4Z" };
static const char* const k_RECT[] = { "M3 3.2H13A.8 .8 0 0 1 13.8 4V12A.8 .8 0 0 1 13 12.8H3A.8 .8 0 0 1 2.2 12V4A.8 .8 0 0 1 3 3.2Z" };
static const char* const k_ELLIPSE[] = { "M2 8a6 6 0 1 0 12 0a6 6 0 1 0 -12 0" };
static const char* const k_POLYGON[] = { "M8 1.9L13.4 5V11L8 14.1L2.6 11V5Z" };
static const char* const k_STAR[] = { "M8 1.8L9.9 5.8L14.2 6.3L11 9.3L11.9 13.6L8 11.5L4.1 13.6L5 9.3L1.8 6.3L6.1 5.8Z" };
static const char* const k_TEXT[] = { "M3.2 5V2.9H12.8V5", "M8 2.9V13.1", "M6.2 13.1H9.8" };
static const char* const k_ALIGN_LEFT[] = { "M1.6 1.5H3V14.5H1.6Z", "M4.6 3.4H13.6V6.8H4.6Z", "M4.6 9.2H10V12.6H4.6Z" };
static const char* const k_ALIGN_HCENTER[] = { "M7.3 1.5H8.7V3.4H13V6.8H8.7V9.2H11.2V12.6H8.7V14.5H7.3V12.6H4.8V9.2H7.3V6.8H3V3.4H7.3Z" };
static const char* const k_ALIGN_RIGHT[] = { "M13 1.5H14.4V14.5H13Z", "M2.4 3.4H11.4V6.8H2.4Z", "M6 9.2H11.4V12.6H6Z" };
static const char* const k_ALIGN_TOP[] = { "M1.5 1.6H14.5V3H1.5Z", "M3.4 4.6H6.8V13.6H3.4Z", "M9.2 4.6H12.6V10H9.2Z" };
static const char* const k_ALIGN_VCENTER[] = { "M1.5 7.3H3.4V3H6.8V7.3H9.2V4.8H12.6V7.3H14.5V8.7H12.6V11.2H9.2V8.7H6.8V13H3.4V8.7H1.5Z" };
static const char* const k_ALIGN_BOTTOM[] = { "M1.5 13H14.5V14.4H1.5Z", "M3.4 2.4H6.8V11.4H3.4Z", "M9.2 6H12.6V11.4H9.2Z" };
static const char* const k_DIST_H[] = { "M1.6 1.5H3V14.5H1.6Z", "M13 1.5H14.4V14.5H13Z", "M6 4H10V12H6Z" };
static const char* const k_DIST_V[] = { "M1.5 1.6H14.5V3H1.5Z", "M1.5 13H14.5V14.4H1.5Z", "M4 6H12V10H4Z" };
static const char* const k_SPACE_H[] = { "M1.4 3H4.6V13H1.4Z", "M11.4 3H14.6V13H11.4Z", "M5.8 7.3H10.2V8.7H5.8Z" };
static const char* const k_SPACE_V[] = { "M3 1.4H13V4.6H3Z", "M3 11.4H13V14.6H3Z", "M7.3 5.8H8.7V10.2H7.3Z" };
static const char* const k_SWAP[] = { "M2 5.2H13.4", "M10.6 2.2L13.6 5.2L10.6 8.2", "M14 10.8H2.6", "M5.4 7.8L2.4 10.8L5.4 13.8" };
static const char* const k_CHEVRON_RIGHT[] = { "M6 3.6L10.4 8L6 12.4" };
static const char* const k_CHEVRON_DOWN[] = { "M3.6 6L8 10.4L12.4 6" };
static const char* const k_FOLDER[] = { "M2.8 3H6.1L7.7 4.7H13.2A1 1 0 0 1 14.2 5.7V12A1 1 0 0 1 13.2 13H2.8A1 1 0 0 1 1.8 12V4A1 1 0 0 1 2.8 3Z" };
static const char* const k_FILE[] = { "M4 1.8H9.4L13 5.4V13.2A1 1 0 0 1 12 14.2H4A1 1 0 0 1 3 13.2V2.8A1 1 0 0 1 4 1.8Z", "M9.2 2V5.6H12.8" };
static const char* const k_FILE_VIDEO[] = { "M4 1.8H9.4L13 5.4V13.2A1 1 0 0 1 12 14.2H4A1 1 0 0 1 3 13.2V2.8A1 1 0 0 1 4 1.8Z", "M6.6 7.4L10.2 9.6L6.6 11.8Z" };
static const char* const k_FILE_AUDIO[] = { "M4 1.8H9.4L13 5.4V13.2A1 1 0 0 1 12 14.2H4A1 1 0 0 1 3 13.2V2.8A1 1 0 0 1 4 1.8Z", "M9.2 11V6.8L10.8 7.6", "M6.4 11a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0" };
static const char* const k_FILE_IMAGE[] = { "M3.2 2.6H12.8A1 1 0 0 1 13.8 3.6V12.4A1 1 0 0 1 12.8 13.4H3.2A1 1 0 0 1 2.2 12.4V3.6A1 1 0 0 1 3.2 2.6Z", "M2.4 11.4L6 7.8L8.6 10.4L10.4 8.8L13.6 11.8", "M9.8 5.8H10.4" };
static const char* const k_DRIVE[] = { "M2.8 8.6H13.2A1 1 0 0 1 14.2 9.6V12A1 1 0 0 1 13.2 13H2.8A1 1 0 0 1 1.8 12V9.6A1 1 0 0 1 2.8 8.6Z", "M2.2 9L4 3.8A1.2 1.2 0 0 1 5.1 3H10.9A1.2 1.2 0 0 1 12 3.8L13.8 9", "M11 10.8H11.4" };
static const char* const k_REFRESH[] = { "M13.2 8.4A5.2 5.2 0 1 1 11.8 4.4", "M12.4 1.6V4.9H9.1" };
static const char* const k_SEARCH[] = { "M2 6.8a4.8 4.8 0 1 0 9.6 0a4.8 4.8 0 1 0 -9.6 0", "M10.4 10.4L14.2 14.2" };
static const char* const k_PLUS[] = { "M8 2.8V13.2", "M2.8 8H13.2" };
static const char* const k_MINUS[] = { "M2.8 8H13.2" };
static const char* const k_MIC[] = { "M8 1.8A2.2 2.2 0 0 1 10.2 4V7.6A2.2 2.2 0 0 1 5.8 7.6V4A2.2 2.2 0 0 1 8 1.8Z", "M3.4 7.4A4.6 4.6 0 0 0 12.6 7.4", "M8 12V14.2" };
static const char* const k_SPEAKER[] = { "M2 6H4.4L8 2.9V13.1L4.4 10H2Z", "M10.8 5.6A3.4 3.4 0 0 1 10.8 10.4", "M12.8 3.6A6.2 6.2 0 0 1 12.8 12.4" };
static const char* const k_LOOPBACK[] = { "M3 6H11A3 3 0 0 1 11 12H4.6", "M5.6 3.4L3 6L5.6 8.6" };
static const char* const k_MONITOR[] = { "M2.6 2.6H13.4A.9 .9 0 0 1 14.3 3.5V10A.9 .9 0 0 1 13.4 10.9H2.6A.9 .9 0 0 1 1.7 10V3.5A.9 .9 0 0 1 2.6 2.6Z", "M5.4 13.8H10.6", "M8 11V13.6" };
static const char* const k_CAMERA[] = { "M2.6 4.4H9.4A1 1 0 0 1 10.4 5.4V10.6A1 1 0 0 1 9.4 11.6H2.6A1 1 0 0 1 1.6 10.6V5.4A1 1 0 0 1 2.6 4.4Z", "M10.6 7.2L14.4 5V11L10.6 8.8" };
static const char* const k_WINDOW[] = { "M2.8 2.6H13.2A1 1 0 0 1 14.2 3.6V12.4A1 1 0 0 1 13.2 13.4H2.8A1 1 0 0 1 1.8 12.4V3.6A1 1 0 0 1 2.8 2.6Z", "M2 5.8H14" };
static const char* const k_BUS[] = { "M2.6 5.8V10.2", "M6.2 2.6V13.4", "M9.8 4.8V11.2", "M13.4 6.6V9.4" };
static const char* const k_FILTER[] = { "M2 3H14L9.4 8.4V13.2L6.6 11.8V8.4Z" };
static const char* const k_SHIELD[] = { "M8 1.8L13.2 3.8V7.8C13.2 10.8 11 13 8 14.2C5 13 2.8 10.8 2.8 7.8V3.8Z" };
static const char* const k_PLAY[] = { "M4.4 2.2L13.6 8L4.4 13.8Z" };
static const char* const k_PAUSE[] = { "M4 2.6H6.8V13.4H4Z", "M9.2 2.6H12V13.4H9.2Z" };
static const char* const k_STEP_BACK[] = { "M3 2.8H4.8V13.2H3Z", "M13 2.8V13.2L5.6 8Z" };
static const char* const k_STEP_FWD[] = { "M11.2 2.8H13V13.2H11.2Z", "M3 2.8V13.2L10.4 8Z" };
static const char* const k_STOP[] = { "M3.2 3.2H12.8V12.8H3.2Z" };
static const char* const k_RECORD[] = { "M3 8a5 5 0 1 0 10 0a5 5 0 1 0 -10 0" };
static const char* const k_KEY[] = { "M2.6 4H13.4A1 1 0 0 1 14.4 5V11A1 1 0 0 1 13.4 12H2.6A1 1 0 0 1 1.6 11V5A1 1 0 0 1 2.6 4Z", "M4.4 6.6H4.6", "M8 6.6H8.1", "M11.4 6.6H11.6", "M5 9.4H11" };
static const char* const k_TAG[] = { "M2.2 2.2H7.8L14 8.4L8.4 14L2.2 7.8Z", "M5 5H5.2" };
static const char* const k_FX[] = { "M6.4 3.2C4.9 2.6 4.4 3.6 4.2 4.8L2.9 12.2", "M2.4 6.6H6", "M8.4 7L13 12.4", "M13 7L8.4 12.4" };
static const char* const k_KEYFRAME[] = { "M8 1.8L14.2 8L8 14.2L1.8 8Z" };
static const char* const k_SLIDERS[] = { "M2 4.6H8.2", "M12.2 4.6H14", "M8.4 4.6a1.9 1.9 0 1 0 3.8 0a1.9 1.9 0 1 0 -3.8 0", "M2 11.4H3.8", "M7.8 11.4H14", "M4 11.4a1.9 1.9 0 1 0 3.8 0a1.9 1.9 0 1 0 -3.8 0" };
static const char* const k_MORE[] = { "M1.8 8a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0", "M6.6 8a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0", "M11.4 8a1.4 1.4 0 1 0 2.8 0a1.4 1.4 0 1 0 -2.8 0" };

static const char* const k_DUPLICATE[] = { "M6.4 5.2H12.8A1.2 1.2 0 0 1 14 6.4V12.8A1.2 1.2 0 0 1 12.8 14H6.4A1.2 1.2 0 0 1 5.2 12.8V6.4A1.2 1.2 0 0 1 6.4 5.2Z", "M2.8 10.6A1 1 0 0 1 2 9.6V3.2A1.2 1.2 0 0 1 3.2 2H9.6A1 1 0 0 1 10.6 2.8", "M9.6 7.4V11.8", "M7.4 9.6H11.8" };
static const char* const k_PENCIL[] = { "M10.9 2.6L13.4 5.1L5.4 13.1L2.2 13.8L2.9 10.6Z", "M9.2 4.3L11.7 6.8" };

static const GrSvg kIcons[GR_ICON_COUNT] = {
    [GR_ICON_DUPLICATE] = { k_DUPLICATE, 4, 16.0f, 16.0f, 1.4f, false },
    [GR_ICON_PENCIL] = { k_PENCIL, 2, 16.0f, 16.0f, 1.4f, false },
    [GR_ICON_EYE] = { k_EYE, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_EYE_OFF] = { k_EYE_OFF, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_LOCK] = { k_LOCK, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_UNLOCK] = { k_UNLOCK, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_TRASH] = { k_TRASH, 5, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_ARROW_UP] = { k_ARROW_UP, 2, 16.0f, 16.0f, 1.8f, false },
    [GR_ICON_ARROW_DOWN] = { k_ARROW_DOWN, 2, 16.0f, 16.0f, 1.8f, false },
    [GR_ICON_GROUP] = { k_GROUP, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_POINTER] = { k_POINTER, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_RECT] = { k_RECT, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_ELLIPSE] = { k_ELLIPSE, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_POLYGON] = { k_POLYGON, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_STAR] = { k_STAR, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_TEXT] = { k_TEXT, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_ALIGN_LEFT] = { k_ALIGN_LEFT, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_ALIGN_HCENTER] = { k_ALIGN_HCENTER, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_ALIGN_RIGHT] = { k_ALIGN_RIGHT, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_ALIGN_TOP] = { k_ALIGN_TOP, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_ALIGN_VCENTER] = { k_ALIGN_VCENTER, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_ALIGN_BOTTOM] = { k_ALIGN_BOTTOM, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_DIST_H] = { k_DIST_H, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_DIST_V] = { k_DIST_V, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_SPACE_H] = { k_SPACE_H, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_SPACE_V] = { k_SPACE_V, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_SWAP] = { k_SWAP, 4, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_CHEVRON_RIGHT] = { k_CHEVRON_RIGHT, 1, 16.0f, 16.0f, 1.8f, false },
    [GR_ICON_CHEVRON_DOWN] = { k_CHEVRON_DOWN, 1, 16.0f, 16.0f, 1.8f, false },
    [GR_ICON_FOLDER] = { k_FOLDER, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_FILE] = { k_FILE, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_FILE_VIDEO] = { k_FILE_VIDEO, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_FILE_AUDIO] = { k_FILE_AUDIO, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_FILE_IMAGE] = { k_FILE_IMAGE, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_DRIVE] = { k_DRIVE, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_REFRESH] = { k_REFRESH, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_SEARCH] = { k_SEARCH, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_PLUS] = { k_PLUS, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_MINUS] = { k_MINUS, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_MIC] = { k_MIC, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_SPEAKER] = { k_SPEAKER, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_LOOPBACK] = { k_LOOPBACK, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_MONITOR] = { k_MONITOR, 3, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_CAMERA] = { k_CAMERA, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_WINDOW] = { k_WINDOW, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_BUS] = { k_BUS, 4, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_FILTER] = { k_FILTER, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_SHIELD] = { k_SHIELD, 1, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_PLAY] = { k_PLAY, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_PAUSE] = { k_PAUSE, 2, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_STEP_BACK] = { k_STEP_BACK, 2, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_STEP_FWD] = { k_STEP_FWD, 2, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_STOP] = { k_STOP, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_RECORD] = { k_RECORD, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_KEY] = { k_KEY, 5, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_TAG] = { k_TAG, 2, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_FX] = { k_FX, 4, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_KEYFRAME] = { k_KEYFRAME, 1, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_SLIDERS] = { k_SLIDERS, 6, 16.0f, 16.0f, 1.5f, false },
    [GR_ICON_MORE] = { k_MORE, 3, 16.0f, 16.0f, 0.0f, false },
    [GR_ICON_LOGO]     = { kLogo,     2, 708.66f, 708.66f, 0.0f, false },
    [GR_ICON_MINIMIZE] = { kMinimize, 1, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_MAXIMIZE] = { kMaximize, 1, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_RESTORE]  = { kRestore,  2, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_CLOSE]    = { kClose,    2, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_CHECK]    = { kCheck,    1, 10.0f, 10.0f, 1.2f, false },
    [GR_ICON_UNDOCK]   = { kUndock,   3, 10.0f, 10.0f, 1.0f, true },
    [GR_ICON_DOCK]     = { kDock,     4, 10.0f, 10.0f, 1.0f, true },
};
const GrSvg* gr_icon_svg(GrIconId id) { return (int)id >= 0 && id < GR_ICON_COUNT ? &kIcons[id] : NULL; }

struct GrIcons {
    GrAtlas*            atlas;
    GrMap               index;          /* id | px << 8 -> position in `slots` */
    GR_VEC(GrAtlasSlot) slots;
    uint32_t            generation;
};

GrIcons* gr_icons_create(GrAtlas* atlas) {
    GrIcons* ic = (GrIcons*)calloc(1, sizeof *ic);
    if (ic) { ic->atlas = atlas; ic->generation = atlas->generation; }
    return ic;
}

void gr_icons_destroy(GrIcons* ic) {
    if (!ic) return;
    gr_map_free(&ic->index);
    gr_vec_free(&ic->slots);
    free(ic);
}

bool gr_icon(GrIcons* ic, GrIconId id, int px, GrAtlasSlot* out) {
    if (px <= 0 || px > 1024 || (int)id < 0 || id >= GR_ICON_COUNT) return false;
    if (ic->generation != ic->atlas->generation) {
        gr_map_clear(&ic->index);
        gr_vec_clear(&ic->slots);
        ic->generation = ic->atlas->generation;
    }
    const uint64_t key = (uint64_t)id | ((uint64_t)px << 8);
    uint64_t at;
    if (gr_map_get(&ic->index, key, &at)) { *out = ic->slots.items[at]; return true; }
    uint8_t* buf = (uint8_t*)malloc((size_t)px * (size_t)px);
    if (!buf) return false;
    bool ok = gr_svg_raster(&kIcons[id], px, px, 0.0f, buf) && gr_atlas_alloc(ic->atlas, px, px, out);
    if (ok) {
        gr_atlas_put(ic->atlas, *out, buf, px);
        if (gr_vec_push(&ic->slots, *out)) gr_map_put(&ic->index, key, ic->slots.count - 1u);
    }
    free(buf);
    return ok;
}
