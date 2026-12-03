/* Card Pull's version. A build passes its number as CP_VERSION_BUILD (the higher of VERSION
   and the release tag it's built on: tools/build_version.sh); CI also rewrites this file and
   VERSION with each release's number (tools/set_version.sh). */
#ifndef CP_VERSION_H
#define CP_VERSION_H
#ifdef CP_VERSION_BUILD          /* the build passes its number (tools/build_version.sh) */
#define CP_VERSION_STR_(x) #x
#define CP_VERSION_STR(x)  CP_VERSION_STR_(x)
#define CP_VERSION    CP_VERSION_STR(CP_VERSION_BUILD)
#define CP_VERSION_RC CP_VERSION_BUILD_RC
#else
#define CP_VERSION    "0.1.4"
#define CP_VERSION_RC 0,1,4,0
#endif
#endif
