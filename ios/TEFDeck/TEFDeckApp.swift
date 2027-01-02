import SwiftUI

@main
struct TEFDeckApp: App {
    @StateObject private var vm = RadioViewModel.shared
    @StateObject private var loc = LocalizationManager.shared
    @StateObject private var appearance = AppearanceManager.shared

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environmentObject(vm)
                .environmentObject(loc)
                .environmentObject(appearance)
                .preferredColorScheme(appearance.preferredScheme)
        }
    }
}

struct ContentView: View {
    @EnvironmentObject var vm: RadioViewModel
    @EnvironmentObject var loc: LocalizationManager
    @Environment(\.scenePhase) private var scenePhase
    @State private var selectedTab = LaunchConfig.initialTab

    var body: some View {
        ZStack(alignment: .top) {
            TabView(selection: $selectedTab) {
                TunerView()
                    .tabItem { Label(loc.t("tab_tuner"), systemImage: "dot.radiowaves.left.and.right") }
                    .tag(0)
                SpectrumView()
                    .tabItem { Label(loc.t("tab_spectrum"), systemImage: "waveform.path.ecg") }
                    .tag(1)
                FavoritesServersView(selectedTab: $selectedTab)
                    .tabItem { Label(loc.t("tab_servers"), systemImage: "star") }
                    .tag(2)
            }
            .tint(Theme.accent)

            if let toast = vm.toast {
                ToastView(text: toast)
                    .padding(.horizontal, 24)
                    .padding(.top, 4)
                    .transition(.move(edge: .top).combined(with: .opacity))
                    .zIndex(10)
            }
        }
        .animation(.spring(response: 0.3, dampingFraction: 0.82), value: vm.toast)
        .onAppear {
            vm.setActiveTab(selectedTab)
            vm.handleScenePhase(scenePhase)
        }
        .onChange(of: selectedTab) { tab in
            vm.setActiveTab(tab)
        }
        .onChange(of: scenePhase) { phase in
            vm.handleScenePhase(phase)
        }
    }
}
