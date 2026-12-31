/**
 * FreeRDP: A Remote Desktop Protocol Implementation
 * Native macOS client: what is behind a translucent RemoteApp window
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

import AppKit

/// The content of a menu, with the blurred background that Windows leaves to the client.
///
/// Windows draws its menus nearly opaque and expects to see what is behind them only as a blur.
/// Their shadow is a part of the picture as well, and must not become a blurred frame.
final class BackdropView: NSView {
	private let picture: RemoteView
	private let blur = NSVisualEffectView()
	/// What the blur shows now. Every change of it is visible, so it only follows a new shape.
	private var shape: TranslucentShape?

	init(picture: RemoteView) {
		self.picture = picture
		super.init(frame: picture.frame)
		blur.material = .menu
		blur.blendingMode = .behindWindow
		/* A menu never belongs to the active window. */
		blur.state = .active
		blur.isHidden = true
		/* The picture starts at the top. */
		blur.autoresizingMask = [.minYMargin]
		addSubview(blur)
		picture.frame = bounds
		picture.autoresizingMask = [.width, .height]
		addSubview(picture)
	}

	@available(*, unavailable)
	required init?(coder: NSCoder) {
		fatalError("not used")
	}

	/// The server draws a menu again for every item under the pointer: this has to be cheap.
	func pictureChanged(scale: CGFloat) {
		let shape = picture.remoteFrame.flatMap { TranslucentShape($0.surface) }
		let height = bounds.height
		let frame = shape.map {
			NSRect(x: CGFloat($0.left) / scale, y: height - CGFloat($0.bottom) / scale,
			       width: CGFloat($0.right - $0.left) / scale, height: CGFloat($0.bottom - $0.top) / scale)
		}
		if let frame, frame != blur.frame {
			blur.frame = frame
		}
		guard shape != self.shape else { return }
		if let shape {
			if shape.radius != self.shape?.radius {
				blur.maskImage = Self.roundedMask(radius: CGFloat(shape.radius) / scale)
			}
			if shape.isDark != self.shape?.isDark {
				/* The colors are those of the server, not of this Mac. */
				blur.appearance = NSAppearance(named: shape.isDark ? .darkAqua : .aqua)
			}
		}
		blur.isHidden = shape == nil
		self.shape = shape
	}

	/// Stretches to any size, so that it can stay when the menu grows.
	private static func roundedMask(radius: CGFloat) -> NSImage {
		let side = 2 * radius + 1
		let image = NSImage(size: NSSize(width: side, height: side), flipped: false) { rect in
			NSColor.black.setFill()
			NSBezierPath(roundedRect: rect, xRadius: radius, yRadius: radius).fill()
			return true
		}
		image.capInsets = NSEdgeInsets(top: radius, left: radius, bottom: radius, right: radius)
		image.resizingMode = .stretch
		return image
	}
}

/// The rounded rectangle in a picture that lets the background through, without its shadow. In pixels
/// from the top left.
struct TranslucentShape: Equatable {
	let left, top, right, bottom: Int
	let radius: Int
	let isDark: Bool

	/// Shadows are fainter than this, the background of a menu is stronger.
	private static let minimumAlpha: UInt8 = 128
	private static let samples = 24

	/// - Returns: nil if there is nothing to see through, or it is no rectangle
	init?(_ surface: IOSurface) {
		guard surface.lock(options: .readOnly, seed: nil) == kIOReturnSuccess else { return nil }
		defer { surface.unlock(options: .readOnly, seed: nil) }
		let width = surface.width, height = surface.height, stride = surface.bytesPerRow
		let pixels = surface.baseAddress.assumingMemoryBound(to: UInt8.self)
		let isInside = { (x: Int, y: Int) in pixels[y * stride + x * 4 + 3] >= Self.minimumAlpha }

		/* Only a few lines and samples: a menu has some hundred thousand pixels. */
		let middleX = width / 2, middleY = height / 2
		guard let left = (0 ..< width).first(where: { isInside($0, middleY) }),
		      let right = (0 ..< width).last(where: { isInside($0, middleY) }),
		      let top = (0 ..< height).first(where: { isInside(middleX, $0) }),
		      let bottom = (0 ..< height).last(where: { isInside(middleX, $0) }),
		      right - left >= Self.samples, bottom - top >= Self.samples
		else { return nil }

		var inside = 0, translucent = 0, brightness = 0
		for row in 0 ..< Self.samples {
			for column in 0 ..< Self.samples {
				let x = left + (right - left) * (2 * column + 1) / (2 * Self.samples)
				let y = top + (bottom - top) * (2 * row + 1) / (2 * Self.samples)
				guard isInside(x, y) else { continue }
				inside += 1
				let pixel = pixels + y * stride + x * 4
				if pixel[3] < 255 {
					translucent += 1
					/* The colors are premultiplied. */
					brightness += Int(pixel[1]) * 255 / Int(pixel[3])
				}
			}
		}
		let all = Self.samples * Self.samples
		guard inside * 20 >= all * 19, translucent * 4 >= all else { return nil }

		self.left = left
		self.top = top
		self.right = right + 1
		self.bottom = bottom + 1
		let limit = min(right - left, bottom - top) / 2
		radius = (0 ..< limit).first { isInside(left + $0, top) } ?? limit
		isDark = brightness / translucent < 128
	}
}
