import SwiftUI
import UIKit

@main
struct TEFDeckApp: App {
    @StateObject private var vm = RadioViewModel.shared

    var body: some Scene {
        WindowGroup {
            ContentView()
                .environmentObject(vm)
        }
    }
}

struct ContentView: View {
    @EnvironmentObject var vm: RadioViewModel
    @State private var selectedTab = 0

    var body: some View {
        ZStack(alignment: .top) {
            TabView(selection: $selectedTab) {
                TunerView()
                    .tabItem { Label("调谐", systemImage: "dot.radiowaves.left.and.right") }
                    .tag(0)
                SpectrumView()
                    .tabItem { Label("频谱", systemImage: "waveform.path.ecg") }
                    .tag(1)
                FavoritesServersView(selectedTab: $selectedTab)
                    .tabItem { Label("收藏与主机", systemImage: "star") }
                    .tag(2)
            }
            .tint(Theme.accent)
            .onAppear {
                let appearance = UITabBarAppearance()
                appearance.configureWithDefaultBackground()
                UITabBar.appearance().standardAppearance = appearance
                UITabBar.appearance().scrollEdgeAppearance = appearance
            }

            if let toast = vm.toast {
                ToastView(text: toast)
                    .padding(.top, 6)
                    .transition(.move(edge: .top).combined(with: .opacity))
                    .zIndex(10)
            }
        }
        .animation(.spring(response: 0.3, dampingFraction: 0.82), value: vm.toast)
    }
}
