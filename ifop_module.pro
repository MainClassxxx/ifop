QT = core gui network serialport serialbus concurrent websockets

CONFIG += c++17 cmdline
# 不链接 libGL，配合 QT_XCB_GL_INTEGRATION=none 走纯 X11 光栅渲染
QMAKE_LIBS_OPENGL =

VERSION = 2.2.0
DEFINES += APP_VERSION_STRING=\\\"$$VERSION\\\"

TARGET = ifop_module

# Sysroot：优先 Kit 的 QT_SYSROOT，可用 OPENCV_SYSROOT 环境变量覆盖
isEmpty(OPENCV_SYSROOT) {
    OPENCV_SYSROOT = $$(OPENCV_SYSROOT)
}
isEmpty(OPENCV_SYSROOT) {
    OPENCV_SYSROOT = $$[QT_SYSROOT]
}

# Debian 多架构 rootfs 与 Buildroot 单 lib 目录布局
contains(DISTRO_OPTS, deb-multi-arch) {
    OPENCV_LIB_SUBDIR = usr/lib/aarch64-linux-gnu
    RKNN_LIB_SUBDIR = usr/lib/librk
    USE_DEBIAN_LAPACK = true
} else {
    OPENCV_LIB_SUBDIR = usr/lib
    RKNN_LIB_SUBDIR = usr/lib
    USE_DEBIAN_LAPACK = false
}

# RKNN API：sysroot/usr/include/rknn（Buildroot SDK 默认布局）
!isEmpty(OPENCV_SYSROOT) {
    RKNN_INC = $$OPENCV_SYSROOT/usr/include/rknn
} else:exists(/usr/include/rknn/rknn_api.h) {
    # 板端本机构建（无交叉 Kit sysroot 时）
    RKNN_INC = /usr/include/rknn
}

!isEmpty(RKNN_INC) {
    exists($$RKNN_INC/rknn_api.h) {
        INCLUDEPATH += $$RKNN_INC
    } else {
        error("RKNN: 缺少 $$RKNN_INC/rknn_api.h（请确认 Kit Sysroot 含 usr/include/rknn/）")
    }
} else {
    error("RKNN: 未设置 Sysroot（Kit QT_SYSROOT 或 export OPENCV_SYSROOT=...）")
}

!isEmpty(OPENCV_SYSROOT) {
    # 板端 OpenCV 4.6（VideoCapture + BGR Mat）
    OPENCV_INC = $$OPENCV_SYSROOT/usr/include/opencv4
    OPENCV_LIBDIR = $$OPENCV_SYSROOT/$$OPENCV_LIB_SUBDIR
    exists($$OPENCV_INC/opencv2/videoio.hpp) {
        DEFINES += HAVE_OPENCV
        INCLUDEPATH += $$OPENCV_INC
    }
} else {
    warning("未设置 OPENCV_SYSROOT 且套件 QT_SYSROOT 为空：跳过 OpenCV 头文件路径。" \
            "交叉编译请确认 Kit 已配置 Sysroot，或 export OPENCV_SYSROOT=/path/to/sysroot")
}

HEADERS += \
    types.h \
    rs485protocol.h \
    apppaths.h \
    yamlparam.h \
    appversion.h \
    appconfig.h \
    countgeometry.h \
    config.h \
    passengerstationreport.h \
    canmanager.h \
    caniothread.h \
    passengercanprotocol.h \
    passengercaningress.h \
    canthread.h \
    serialportmanager.h \
    rs485iothread.h \
    rs485receiver.h \
    rs485thread.h \
    dataioworker.h \
    trafficdatastore.h \
    storage.h \
    vehiclegobals.h \
    systemhealth.h \
    visionstatesnapshot.h \
    passengervehiclestatemachine.h \
    passengerflowcontroller.h \
    vehiclelogicthread.h \
    statemachinethread.h \
    cameratrackworker.h \
    rknnyolodetector.h \
    rknninferservice.h \
    bytetracker.h \
    personcounter.h \
    trackoverlay.h \
    passengervisioncoordinator.h \
    camerathread.h \
    webdownloadhelper.h \
    webremoteserver.h \
    videooutputthread.h \
    websocketthread.h \
    odrunner.h \
    odppthread.h \
    odthread.h \
    applogger.h \
    logthread.h \
    appmain.h \
    screenshotthread.h \
    runled.h


unix {
    !isEmpty(OPENCV_SYSROOT) {
        RKNN_LIBDIR = $$OPENCV_SYSROOT/$$RKNN_LIB_SUBDIR
        exists($$RKNN_LIBDIR/librknnrt.so) {
            LIBS += -L$$RKNN_LIBDIR
        }
    }
    LIBS += -lrknnrt -ldl
    # 无桌面：避免链接 libGL 触发 rockchip DRI 段错误
    LIBS -= -lGL
    QMAKE_POST_LINK += $$QMAKE_MKDIR -p $$shell_path($$OUT_PWD/param) $$escape_expand(\\n\\t)
    exists($$PWD/param/config.yaml) {
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$PWD/param/config.yaml) $$shell_path($$OUT_PWD/param/) $$escape_expand(\\n\\t)
    }
    exists($$PWD/param/count_geometry.yaml) {
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$PWD/param/count_geometry.yaml) $$shell_path($$OUT_PWD/param/) $$escape_expand(\\n\\t)
    }
    exists($$PWD/param/config.yaml.example) {
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$PWD/param/config.yaml.example) $$shell_path($$OUT_PWD/param/) $$escape_expand(\\n\\t)
    }
    exists($$PWD/param/count_geometry.yaml.example) {
        QMAKE_POST_LINK += $$QMAKE_COPY $$shell_path($$PWD/param/count_geometry.yaml.example) $$shell_path($$OUT_PWD/param/) $$escape_expand(\\n\\t)
    }
    exists($$PWD/model) {
        QMAKE_POST_LINK += cp -a $$shell_path($$PWD/model) $$shell_path($$OUT_PWD/) $$escape_expand(\\n\\t)
    }
    exists($$PWD/od_pp) {
        QMAKE_POST_LINK += cp -a $$shell_path($$PWD/od_pp) $$shell_path($$OUT_PWD/) $$escape_expand(\\n\\t)
        QMAKE_POST_LINK += chmod +x $$shell_path($$OUT_PWD/od_pp/od_pp) $$escape_expand(\\n\\t)
    }
    exists($$PWD/web) {
        QMAKE_POST_LINK += cp -a $$shell_path($$PWD/web) $$shell_path($$OUT_PWD/) $$escape_expand(\\n\\t)
    }
}

SOURCES += \
    rs485protocol.cpp \
    yamlparam.cpp \
    apppaths.cpp \
    appconfig.cpp \
    countgeometry.cpp \
    canmanager.cpp \
    caniothread.cpp \
    passengercanprotocol.cpp \
    passengercaningress.cpp \
    serialportmanager.cpp \
    rs485iothread.cpp \
    rs485receiver.cpp \
    dataioworker.cpp \
    trafficdatastore.cpp \
    vehiclegobals.cpp \
    systemhealth.cpp \
    visionstatesnapshot.cpp \
    passengervehiclestatemachine.cpp \
    passengerflowcontroller.cpp \
    vehiclelogicthread.cpp \
    cameratrackworker.cpp \
    rknninferservice.cpp \
    rknnyolodetector.cpp \
    bytetracker.cpp \
    personcounter.cpp \
    trackoverlay.cpp \
    passengervisioncoordinator.cpp \
    webremoteserver.cpp \
    webdownloadhelper.cpp \
    videooutputthread.cpp \
    odrunner.cpp \
    odppthread.cpp \
    logthread.cpp \
    applogger.cpp \
    appmain.cpp \
    main.cpp \
    screenshotthread.cpp \
    runled.cpp


qnx: target.path = /tmp/$${TARGET}/bin
else: unix:!android: target.path = /home/linaro/deploy/bin
!isEmpty(target.path): INSTALLS += target

# OpenCV 放链接末尾，并补齐 core 依赖的 lapack/blas（避免误链 usr/lib 下 armadillo）
!isEmpty(OPENCV_SYSROOT):exists($$OPENCV_INC/opencv2/videoio.hpp) {
    LIBS += -L$$OPENCV_LIBDIR
    LIBS += -lopencv_videoio -lopencv_imgcodecs -lopencv_imgproc -lopencv_core
    equals(USE_DEBIAN_LAPACK, true) {
        # Debian sysroot：lapack/blas 符号链接指向 /etc/alternatives，交叉链接需用实际路径
        LIBS += $$OPENCV_LIBDIR/lapack/liblapack.so.3 $$OPENCV_LIBDIR/blas/libblas.so.3 -lgfortran
    }
}
