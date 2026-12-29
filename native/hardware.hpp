#pragma once
#include "speech.hpp"
#include <QtCore/QStringList>

namespace scriba::pure {

// Profile default before the first-run assistant chooses a machine-specific model.
inline constexpr const char* defaultModel="large-v3-turbo";

inline QString preferredDevice(const QString& configured,const QStringList& available) {
    const auto request=configured.trimmed().toLower();
    const bool automatic=request.isEmpty() || request=="auto";
    if ((automatic || request=="cuda") && available.contains("cuda")) return "CUDA";
    if ((automatic || request=="metal") && available.contains("metal")) return "Metal";
    return "CPU";
}
inline QString preferredDevice(const QString& configured) {
    return preferredDevice(configured,speechBackends());
}

struct Hardware {
    int cores=0;
    double ramGB=0.,freeGB=-1.;
    bool nvidia=false,appleSilicon=false;
    int vramMB=0;
    QString gpuName;
    QStringList backends={"cpu"};
    QString voiceError="Não foi possível verificar os modelos de diarização.";

    QString gpuDescription() const {
        if (nvidia) return vramMB>0 ? QString("GPU NVIDIA (%1 GB)").arg(qRound(vramMB/1024.)) : QString("GPU NVIDIA");
        if (appleSilicon) return "Apple Silicon";
        return gpuName.isEmpty() ? QString("sem GPU dedicada") : gpuName;
    }
};

Hardware probeHardware(const QString& profile);

struct SpeechRecommendation {
    QString model="tiny",device="cpu";
    QStringList reasons;
    bool avoidDiarization=false;
};

inline SpeechRecommendation recommendSpeech(const Hardware& machine,bool installed=false) {
    SpeechRecommendation choice;
    const auto& h=machine;
    if (h.nvidia && h.vramMB>=3000 && h.backends.contains("cuda")) {
        choice.model=defaultModel;
        choice.device="auto";
        choice.reasons<<QString("GPU NVIDIA com %1 GB de VRAM: transcrição acelerada por CUDA com o modelo large-v3-turbo.")
            .arg(h.vramMB/1024.,0,'f',1);
    } else if (h.appleSilicon && h.backends.contains("metal")) {
        choice.model=defaultModel;
        choice.device="auto";
        choice.reasons<<"Apple Silicon: transcrição acelerada por Metal com o modelo large-v3-turbo.";
    } else {
        if (h.nvidia && h.vramMB>0 && h.vramMB<3000)
            choice.reasons<<"GPU NVIDIA com pouca VRAM (<3 GB): transcrição fica na CPU.";
        else if (h.nvidia && !h.backends.contains("cuda"))
            choice.reasons<<"GPU NVIDIA detectada, mas CUDA não está disponível. A transcrição fica na CPU.";
        else if (h.appleSilicon && !h.backends.contains("metal"))
            choice.reasons<<"Apple Silicon detectado, mas Metal não está disponível. A transcrição fica na CPU.";
        else if (h.nvidia && !h.vramMB)
            choice.reasons<<"Não foi possível medir a memória da GPU. Recomendamos usar a CPU.";
        auto prefix=(h.nvidia || h.appleSilicon || !h.gpuName.isEmpty()) ? QString("Nesta máquina: ") : QString("Sem GPU dedicada: ");
        if (h.ramGB>=16 && h.cores>=8) {
            choice.model="medium";
            choice.reasons<<prefix+"o modelo medium é o melhor equilíbrio qualidade/velocidade nesta CPU.";
        } else if (h.ramGB>=8) {
            choice.model="small";
            choice.reasons<<prefix+"o modelo small mantém a transcrição rápida na CPU.";
        } else {
            QString reason=h.ramGB>0 ? QString("Memória limitada (%1 GB)").arg(qRound(h.ramGB)) : QString("Memória desconhecida");
            choice.reasons<<reason+": o modelo tiny garante fluidez; dá para trocar depois nas Configurações.";
        }
    }
    // The speaker models run on the CPU independently of the Whisper backend.
    choice.avoidDiarization=h.ramGB>0 && h.ramGB<16;
    const double downloadGB=choice.model=="tiny" ? 75./1024 : choice.model=="small" ? 460./1024 : 1500./1024;
    if (!installed && h.freeGB>=0 && h.freeGB<downloadGB+2.)
        choice.reasons<<QString("Atenção: só %1 GB livres em disco — os downloads recomendados somam ~%2 GB.")
            .arg(h.freeGB,0,'f',1).arg(downloadGB,0,'f',1);
    return choice;
}

}
