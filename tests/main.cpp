// 测试总入口：汇总各个测试套件。

#include <QApplication>
#include <QDateTime>
#include <cstdio>

int runProtocolTests();
int runNetclientTests();
int runDiscoveryTests();
int runSessionTests();
int runPluginTests();
int runPluginMenuTests();
int runRpcTests();
int runM2Tests();
int runEventTests();
int runM3Tests();
int runM4Tests();
int runM45Tests();
int runPluginPackageTests();
int runEd25519Tests();
int runE2EProcessTests();
int runPluginSourceTests();
int runDiagnosticsTests();
int runCardTests();
int runThemeTests();
int runCircuitTests();
int runFileClientTests();
int runRenderTests();

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    // 渲染测试需要 GUI 平台；无头环境用 offscreen
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", "offscreen");
    }

    QApplication app(argc, argv);

    int failures = 0;
    failures += runProtocolTests();
    failures += runNetclientTests();
    failures += runDiscoveryTests();
    failures += runSessionTests();
    failures += runPluginTests();
    failures += runPluginMenuTests();
    failures += runRpcTests();
    failures += runM2Tests();
    failures += runEventTests();
    failures += runM3Tests();
    failures += runM4Tests();
    failures += runM45Tests();
    failures += runPluginPackageTests();
    failures += runEd25519Tests();
    failures += runE2EProcessTests();
    failures += runPluginSourceTests();
    failures += runDiagnosticsTests();
    failures += runCardTests();
    failures += runThemeTests();
    failures += runCircuitTests();
    failures += runFileClientTests();
    failures += runRenderTests();

    std::printf("\n=== 总计失败 %d 项 ===\n", failures);
    return failures == 0 ? 0 : 1;
}
