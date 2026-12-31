#pragma once
struct Signal {
    const char *key, *name, *unit;
};

inline constexpr Signal signalsList[] = {{"pos", "输出轴位置", "rad"},
                                         {"vel", "输出轴速度", "rad/s"},
                                         {"iq", "Iq 电流", "A"},
                                         {"id", "Id 电流", "A"},
                                         {"vbus", "母线电压", "V"},
                                         {"ibus", "母线电流（估算）", "A"},
                                         {"motorTemp", "电机温度", "°C"},
                                         {"fetTemp", "驱动温度", "°C"},
                                         {"power", "电功率（估算）", "W"},
                                         {"mechanical", "机械功率（估算）", "W"},
                                         {"torque", "输出轴力矩（估算）", "N·m"}};

inline constexpr int defaultPlotSignals[] = {0, 2}; // Position and Iq.
