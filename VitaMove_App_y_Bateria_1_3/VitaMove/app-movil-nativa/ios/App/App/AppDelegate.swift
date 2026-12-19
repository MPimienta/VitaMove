import UIKit
import Capacitor

@UIApplicationMain
class AppDelegate: UIResponder, UIApplicationDelegate {

    var window: UIWindow?

    func application(_ application: UIApplication, didFinishLaunchingWithOptions launchOptions: [UIApplication.LaunchOptionsKey: Any]?) -> Bool {
        // Override point for customization after application launch.
        return true
    }

    func applicationWillResignActive(_ application: UIApplication) {
        // Sent when the application is about to move from active to inactive state. This can occur for certain types of temporary interruptions (such as an incoming phone call or SMS message) or when the user quits the application and it begins the transition to the background state.
        // Use this method to pause ongoing tasks, disable timers, and invalidate graphics rendering callbacks. Games should use this method to pause the game.
    }

    func applicationDidEnterBackground(_ application: UIApplication) {
        // Use this method to release shared resources, save user data, invalidate timers, and store enough application state information to restore your application to its current state in case it is terminated later.
        // If your application supports background execution, this method is called instead of applicationWillTerminate: when the user quits.
    }

    func applicationWillEnterForeground(_ application: UIApplication) {
        // Called as part of the transition from the background to the active state; here you can undo many of the changes made on entering the background.
    }

    func applicationDidBecomeActive(_ application: UIApplication) {
        // Restart any tasks that were paused (or not yet started) while the application was inactive. If the application was previously in the background, optionally refresh the user interface.
    }

    func applicationWillTerminate(_ application: UIApplication) {
        // Called when the application is about to terminate. Save data if appropriate. See also applicationDidEnterBackground:.
    }

    func application(_ application: UIApplication,
                     configurationForConnecting connectingSceneSession: UISceneSession,
                     options: UIScene.ConnectionOptions) -> UISceneConfiguration {
        let config = UISceneConfiguration(name: "Default Configuration",
                                          sessionRole: connectingSceneSession.role)
        config.delegateClass = SceneDelegate.self
        return config
    }
}

// Native location + transport. Does not rely on WebView timers or fetch.
import CoreLocation

@objc(VitaTrackingPlugin)
public class VitaTrackingPlugin: CAPPlugin, CAPBridgedPlugin {
    public let identifier = "VitaTrackingPlugin"
    public let jsName = "VitaTracking"
    public let pluginMethods: [CAPPluginMethod] = [
        CAPPluginMethod(name: "start", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "stop", returnType: CAPPluginReturnPromise),
        CAPPluginMethod(name: "status", returnType: CAPPluginReturnPromise)
    ]
    @objc func start(_ call: CAPPluginCall) {
        DispatchQueue.main.async { NativeTracker.shared.start(call) }
    }
    @objc func stop(_ call: CAPPluginCall) {
        DispatchQueue.main.async { NativeTracker.shared.stop(); call.resolve() }
    }
    @objc func status(_ call: CAPPluginCall) {
        DispatchQueue.main.async {
            NativeTracker.shared.flush()
            call.resolve(NativeTracker.shared.snapshot())
        }
    }
}

class VitaBridgeController: CAPBridgeViewController {
    override func capacitorDidLoad() { bridge?.registerPluginInstance(VitaTrackingPlugin()) }
}

final class NativeTracker: NSObject, CLLocationManagerDelegate, URLSessionTaskDelegate {
    static let shared = NativeTracker()
    private let manager = CLLocationManager()
    private var running = false
    private var pendingCall: CAPPluginCall?
    private var host = "", device = "", auth = ""
    private var queue: [[String: Any]] = []
    private var latest: [String: Any]?
    private var lastAccepted: Double = 0, lastSent: Double = 0
    private var dropped = 0, generation = 0
    private var busy = false, blocked = false
    private var message = "Detenido"
    private var nextRetry = Date.distantPast
    private var task: URLSessionDataTask?
    private var backgroundTask: UIBackgroundTaskIdentifier = .invalid
    private lazy var session: URLSession = {
        let c = URLSessionConfiguration.ephemeral
        c.timeoutIntervalForRequest = 12
        c.timeoutIntervalForResource = 20
        return URLSession(configuration: c, delegate: self, delegateQueue: nil)
    }()
    private var queueURL: URL {
        FileManager.default.urls(for: .applicationSupportDirectory, in: .userDomainMask)[0].appendingPathComponent("vitamove-location.json")
    }
    override init() {
        super.init()
        manager.delegate = self
        manager.desiredAccuracy = kCLLocationAccuracyBest
        manager.distanceFilter = kCLDistanceFilterNone
        manager.activityType = .fitness
        manager.pausesLocationUpdatesAutomatically = false
        manager.showsBackgroundLocationIndicator = true
    }
    func start(_ call: CAPPluginCall) {
        guard !running, pendingCall == nil else { call.reject("Detén el seguimiento antes de iniciar otro"); return }
        let h = call.getString("host") ?? ""
        let d = call.getString("device") ?? ""
        let a = call.getString("auth") ?? ""
        guard let u = URLComponents(string: h), u.scheme == "https", let hostname = u.host, !hostname.isEmpty,
              u.user == nil, u.password == nil, u.query == nil, u.fragment == nil,
              u.path.isEmpty || u.path == "/", UUID(uuidString: d) != nil,
              a.range(of: "^(Bearer|ApiKey) \\S+$", options: .regularExpression) != nil
        else { call.reject("Revisa servidor HTTPS UUID y autorización"); return }
        guard UIApplication.shared.applicationState == .active else { call.reject("Inicia el seguimiento con la app abierta"); return }
        host = h.hasSuffix("/") ? String(h.dropLast()) : h
        device = d; auth = a; pendingCall = call
        if manager.authorizationStatus == .notDetermined { manager.requestWhenInUseAuthorization() }
        else { completePermission() }
    }
    func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        if pendingCall != nil { completePermission() }
        else if running && (manager.authorizationStatus == .denied || manager.authorizationStatus == .restricted || manager.accuracyAuthorization != .fullAccuracy) {
            stop(); message = "Permiso de ubicación precisa retirado"
        }
    }
    private func completePermission() {
        guard let call = pendingCall else { return }
        let status = manager.authorizationStatus
        if status == .notDetermined { return }
        pendingCall = nil
        guard status == .authorizedAlways || status == .authorizedWhenInUse,
              manager.accuracyAuthorization == .fullAccuracy else {
            auth = ""; call.reject("Activa Localización y Ubicación precisa para VitaMove en Ajustes del iPhone"); return
        }
        running = true; blocked = false; generation += 1
        lastAccepted = 0; nextRetry = .distantPast
        queue = []
        if let data = try? Data(contentsOf: queueURL),
           let saved = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
           saved["target"] as? String == host + "/" + device,
           let items = saved["items"] as? [[String: Any]] { queue = Array(items.suffix(1000)) }
        manager.allowsBackgroundLocationUpdates = true
        manager.startUpdatingLocation()
        message = "Buscando una posición precisa…"
        call.resolve(); flush()
    }
    func stop() {
        running = false; generation += 1
        manager.stopUpdatingLocation(); manager.allowsBackgroundLocationUpdates = false
        pendingCall?.reject("Inicio cancelado"); pendingCall = nil
        task?.cancel(); task = nil; busy = false
        endBackgroundTask()
        auth = ""; queue = []; blocked = false
        try? FileManager.default.removeItem(at: queueURL)
        message = "Detenido · pendientes locales borrados"
    }
    func snapshot() -> [String: Any] {
        var result: [String: Any] = ["running": running, "message": message, "pending": queue.count, "dropped": dropped, "lastSent": lastSent]
        if let latest = latest { result["location"] = latest }
        return result
    }
    static func accept(lat: Double, lon: Double, accuracy: Double, ts: Double, now: Double, previous: Double) -> Bool {
        lat.isFinite && lon.isFinite && accuracy.isFinite && abs(lat) <= 90 && abs(lon) <= 180 && accuracy >= 0 && accuracy <= 50 && ts > previous && ts > 0 && now - ts <= 15000 && ts - now <= 1000
    }
    func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        guard running else { return }
        let now = Date().timeIntervalSince1970 * 1000
        for l in locations.sorted(by: { $0.timestamp < $1.timestamp }) {
            let ts = l.timestamp.timeIntervalSince1970 * 1000
            if l.sourceInformation?.isSimulatedBySoftware == true { continue }
            guard Self.accept(lat: l.coordinate.latitude, lon: l.coordinate.longitude, accuracy: l.horizontalAccuracy, ts: ts, now: now, previous: lastAccepted) else { continue }
            if lastAccepted > 0 && ts - lastAccepted < 30000 { continue }
            lastAccepted = ts
            latest = ["latitude": l.coordinate.latitude, "longitude": l.coordinate.longitude, "accuracy": l.horizontalAccuracy, "ts": ts]
            guard queue.count < 1000 else { dropped += 1; message = "Cola llena: nueva muestra descartada"; continue }
            queue.append(["ts": Int64(ts), "values": ["latitude": l.coordinate.latitude, "longitude": l.coordinate.longitude, "accuracy_m": l.horizontalAccuracy, "location_ts": Int64(ts), "source": "phone_location", "location_source": "ios_native"]])
            persist()
        }
        flush()
    }
    func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
        message = "Sin lectura GPS válida: comprueba los permisos y sal al exterior"
        if let e = error as? CLError, e.code == .denied { stop(); message = "Permiso de ubicación denegado" }
    }
    private func persist() {
        do {
            try FileManager.default.createDirectory(at: queueURL.deletingLastPathComponent(), withIntermediateDirectories: true)
            let data = try JSONSerialization.data(withJSONObject: ["target": host + "/" + device, "items": queue])
            try data.write(to: queueURL, options: [.atomic, .completeFileProtectionUntilFirstUserAuthentication])
            var url = queueURL
            var values = URLResourceValues(); values.isExcludedFromBackup = true
            try url.setResourceValues(values)
        } catch { message = "No se pudo guardar la cola local" }
    }
    private func endBackgroundTask() {
        if backgroundTask != .invalid { UIApplication.shared.endBackgroundTask(backgroundTask); backgroundTask = .invalid }
    }
    func flush() {
        guard running, !busy, !blocked, !queue.isEmpty, Date() >= nextRetry,
              let url = URL(string: host + "/api/plugins/telemetry/DEVICE/" + device + "/timeseries/ANY") else { return }
        let count = min(50, queue.count), ticket = generation
        var request = URLRequest(url: url)
        request.httpMethod = "POST"
        request.setValue(auth, forHTTPHeaderField: "X-Authorization")
        request.setValue("application/json", forHTTPHeaderField: "Content-Type")
        request.httpBody = try? JSONSerialization.data(withJSONObject: Array(queue.prefix(count)))
        busy = true
        backgroundTask = UIApplication.shared.beginBackgroundTask(withName: "VitaMoveTelemetry") { [weak self] in
            self?.task?.cancel(); self?.endBackgroundTask()
        }
        task = session.dataTask(with: request) { [weak self] _, response, error in
            DispatchQueue.main.async {
                guard let self = self, self.running, self.generation == ticket else { return }
                self.busy = false; self.endBackgroundTask(); self.task = nil
                let code = (response as? HTTPURLResponse)?.statusCode ?? 0
                if error == nil && (200..<300).contains(code) {
                    self.queue.removeFirst(count); self.lastSent = Date().timeIntervalSince1970 * 1000
                    self.message = "ThingsBoard aceptó el envío"; self.persist(); self.flush()
                } else if (400..<500).contains(code) && code != 429 {
                    self.blocked = true; self.message = "HTTP \(code): detén y revisa autorización o dispositivo"
                } else {
                    self.nextRetry = Date().addingTimeInterval(30)
                    self.message = "Sin envío confirmado: se reintentará (HTTP \(code))"
                }
            }
        }
        task?.resume()
    }
    // Never forward the authorization header to a redirect target.
    func urlSession(_ session: URLSession, task: URLSessionTask, willPerformHTTPRedirection response: HTTPURLResponse, newRequest request: URLRequest, completionHandler: @escaping (URLRequest?) -> Void) { completionHandler(nil) }
}
